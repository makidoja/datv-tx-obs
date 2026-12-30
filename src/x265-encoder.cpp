// DATV-TX for OBS - a software H.265 encoder (x265) for OBS, which has none of its own
// SPDX-License-Identifier: GPL-3.0-or-later
#include "x265-encoder.hpp"

#include <obs-module.h>
#include <plugin-support.h>

#include <x265.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace datvtx {

struct X265Enc {
	obs_encoder_t *obs = nullptr;
	x265_param *param = nullptr;
	x265_encoder *enc = nullptr;
	x265_picture *pic = nullptr;
	std::vector<uint8_t> out, headers;
};

static const char *x_name(void *)
{
	return "x265 (DATV-TX)";
}

static void x_destroy(void *p)
{
	auto x = (X265Enc *)p;
	if (x->enc)
		x265_encoder_close(x->enc);
	if (x->pic)
		x265_picture_free(x->pic);
	if (x->param)
		x265_param_free(x->param);
	delete x;
}

static bool set(X265Enc *x, const char *k, const std::string &v)
{
	int r = x265_param_parse(x->param, k, v.c_str());
	if (r != 0)
		obs_log(LOG_WARNING, "x265: option %s=%s not accepted (%d)", k, v.c_str(), r);
	return r == 0;
}

static void *x_create(obs_data_t *s, obs_encoder_t *encoder)
{
	auto x = new X265Enc();
	x->obs = encoder;
	video_t *video = obs_encoder_video(encoder);
	const struct video_output_info *voi = video_output_get_info(video);
	uint32_t w = obs_encoder_get_width(encoder), h = obs_encoder_get_height(encoder);
	int kbps = (int)obs_data_get_int(s, "bitrate");
	int keyint_s = (int)obs_data_get_int(s, "keyint_sec");
	const char *preset = obs_data_get_string(s, "preset");
	if (!preset || !*preset)
		preset = "veryfast";
	if (kbps < 10)
		kbps = 10;
	if (keyint_s < 1)
		keyint_s = 5;

	x->param = x265_param_alloc();
	if (!x->param || x265_param_default_preset(x->param, preset, "zerolatency") < 0) {
		obs_log(LOG_ERROR, "x265: preset %s not known", preset);
		x_destroy(x);
		return nullptr;
	}
	char b[64];
	snprintf(b, sizeof(b), "%ux%u", w, h);
	set(x, "input-res", b);
	snprintf(b, sizeof(b), "%u/%u", voi->fps_num, voi->fps_den);
	set(x, "fps", b);
	set(x, "input-csp", "i420");
	// constant bitrate for the channel: VBV of one second at the video budget
	set(x, "bitrate", std::to_string(kbps));
	set(x, "vbv-maxrate", std::to_string(kbps));
	set(x, "vbv-bufsize", std::to_string(kbps));
	int gop = keyint_s * (int)voi->fps_num / (int)(voi->fps_den ? voi->fps_den : 1);
	set(x, "keyint", std::to_string(gop > 0 ? gop : 125));
	set(x, "min-keyint", std::to_string(gop > 0 ? gop : 125));
	set(x, "bframes", "0");
	set(x, "open-gop", "0");
	set(x, "repeat-headers", "0");   // the muxer puts the headers before each keyframe
	set(x, "annexb", "1");
	set(x, "aud", "0");
	set(x, "info", "0");
	set(x, "log-level", "warning");
	if (voi->range == VIDEO_RANGE_FULL)
		set(x, "range", "full");
	if (voi->colorspace == VIDEO_CS_709 || voi->colorspace == VIDEO_CS_SRGB) {
		set(x, "colorprim", "bt709");
		set(x, "transfer", "bt709");
		set(x, "colormatrix", "bt709");
	} else if (voi->colorspace == VIDEO_CS_601) {
		set(x, "colorprim", "smpte170m");
		set(x, "transfer", "smpte170m");
		set(x, "colormatrix", "smpte170m");
	}

	x->enc = x265_encoder_open(x->param);
	if (!x->enc) {
		obs_log(LOG_ERROR, "x265: the encoder didn't open (%ux%u, %d kbit/s)", w, h, kbps);
		x_destroy(x);
		return nullptr;
	}
	x->pic = x265_picture_alloc();
	x265_picture_init(x->param, x->pic);

	x265_nal *nals = nullptr;
	uint32_t n = 0;
	if (x265_encoder_headers(x->enc, &nals, &n) >= 0)
		for (uint32_t i = 0; i < n; i++)
			x->headers.insert(x->headers.end(), nals[i].payload, nals[i].payload + nals[i].sizeBytes);
	obs_log(LOG_INFO, "x265: %ux%u at %u/%u fps, %d kbit/s, keyframe every %d frames, preset %s", w, h, voi->fps_num,
		voi->fps_den, kbps, gop, preset);
	return x;
}

static bool x_encode(void *p, struct encoder_frame *frame, struct encoder_packet *packet, bool *received)
{
	auto x = (X265Enc *)p;
	x265_picture *in = nullptr;
	if (frame) {
		x265_picture_init(x->param, x->pic);
		for (int i = 0; i < 3; i++) {
			x->pic->planes[i] = frame->data[i];
			x->pic->stride[i] = (int)frame->linesize[i];
		}
		x->pic->bitDepth = 8;
		x->pic->colorSpace = X265_CSP_I420;
		x->pic->pts = frame->pts;
		in = x->pic;
	}

	x265_nal *nals = nullptr;
	uint32_t n = 0;
#if X265_BUILD >= 210
	x265_picture outs[MAX_SCALABLE_LAYERS];
	x265_picture *outp[MAX_SCALABLE_LAYERS];
	for (int i = 0; i < MAX_SCALABLE_LAYERS; i++) {
		x265_picture_init(x->param, &outs[i]);
		outp[i] = &outs[i];
	}
	int r = x265_encoder_encode(x->enc, &nals, &n, in, outp);
	x265_picture &out = outs[0];
#else
	x265_picture out;
	x265_picture_init(x->param, &out);
	int r = x265_encoder_encode(x->enc, &nals, &n, in, &out);
#endif
	if (r < 0) {
		obs_log(LOG_ERROR, "x265: encoding failed");
		return false;
	}
	*received = false;
	if (n == 0)
		return true;
	x->out.clear();
	for (uint32_t i = 0; i < n; i++)
		x->out.insert(x->out.end(), nals[i].payload, nals[i].payload + nals[i].sizeBytes);
	packet->data = x->out.data();
	packet->size = x->out.size();
	packet->type = OBS_ENCODER_VIDEO;
	packet->pts = out.pts;
	packet->dts = out.dts;
	packet->keyframe = out.sliceType == X265_TYPE_IDR || out.sliceType == X265_TYPE_I;
	*received = true;
	return true;
}

static bool x_extra(void *p, uint8_t **data, size_t *size)
{
	auto x = (X265Enc *)p;
	if (x->headers.empty())
		return false;
	*data = x->headers.data();
	*size = x->headers.size();
	return true;
}

static void x_defaults(obs_data_t *s)
{
	obs_data_set_default_int(s, "bitrate", 300);
	obs_data_set_default_int(s, "keyint_sec", 5);
	obs_data_set_default_string(s, "preset", "veryfast");
}

static obs_properties_t *x_props(void *)
{
	obs_properties_t *p = obs_properties_create();
	obs_properties_add_int(p, "bitrate", "Bitrate (kbit/s)", 10, 50000, 1);
	obs_properties_add_int(p, "keyint_sec", "Keyframe every (s)", 1, 20, 1);
	obs_property_t *l = obs_properties_add_list(p, "preset", "Preset", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	for (const char *pr : {"ultrafast", "superfast", "veryfast", "faster", "fast", "medium", "slow"})
		obs_property_list_add_string(l, pr, pr);
	return p;
}

static void x_video_info(void *, struct video_scale_info *info)
{
	info->format = VIDEO_FORMAT_I420;
}

void register_x265_encoder()
{
	static obs_encoder_info info = {};
	info.id = kX265EncoderId;
	info.type = OBS_ENCODER_VIDEO;
	info.codec = "hevc";
	info.get_name = x_name;
	info.create = x_create;
	info.destroy = x_destroy;
	info.encode = x_encode;
	info.get_defaults = x_defaults;
	info.get_properties = x_props;
	info.get_extra_data = x_extra;
	info.get_video_info = x_video_info;
	obs_register_encoder(&info);
}

} // namespace datvtx
