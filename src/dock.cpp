// DATV-TX for OBS - the control dock
// SPDX-License-Identifier: GPL-3.0-or-later
#include "dock.hpp"
#include "engine.hpp"

#include <obs-module.h>
#include <util/platform.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMetaObject>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace datvtx {

static QPointer<Dock> g_dock;

static const char *kStartStyle = "QPushButton{background:#2e7d32;color:white;font-weight:bold;padding:6px}";
static const char *kStopStyle = "QPushButton{background:#c62828;color:white;font-weight:bold;padding:6px}";
static const char *kPttOff = "QPushButton{font-weight:bold;padding:6px}";
static const char *kPttOn = "QPushButton{background:#d50000;color:white;font-weight:bold;padding:6px}";

struct Size {
	const char *label;
	int w, h;
};
static const Size kSizes[] = {{"1920 x 1080", 1920, 1080}, {"1280 x 720", 1280, 720}, {"1024 x 576", 1024, 576},
			      {"960 x 540", 960, 540},     {"768 x 432", 768, 432},   {"640 x 360", 640, 360},
			      {"480 x 270", 480, 270},     {"320 x 180", 320, 180},   {"160 x 90", 160, 90}};

Dock::Dock(QWidget *parent) : QWidget(parent)
{
	g_dock = this;
	build();
	load_settings();
	to_form();
	update_rates();

	auto &e = Engine::get();
	e.post_ui = [](std::function<void()> f) {
		if (g_dock)
			QMetaObject::invokeMethod(g_dock.data(), [f] { f(); }, Qt::QueuedConnection);
		else
			f();
	};
	e.on_log = [](const std::string &s) {
		QString q = QString::fromStdString(s);
		if (g_dock)
			QMetaObject::invokeMethod(g_dock.data(), [q] {
				if (g_dock)
					g_dock->add_log(q);
			}, Qt::QueuedConnection);
	};
	e.on_state = [] {
		if (g_dock)
			QMetaObject::invokeMethod(g_dock.data(), "refresh_state", Qt::QueuedConnection);
	};

	timer_ = new QTimer(this);
	connect(timer_, &QTimer::timeout, this, &Dock::on_tick);
	timer_->start(1000);
	refresh_state();
}

Dock::~Dock()
{
	auto &e = Engine::get();
	e.on_log = nullptr;
	e.on_state = nullptr;
}

void Dock::build()
{
	auto outer = new QVBoxLayout(this);
	outer->setContentsMargins(4, 4, 4, 4);

	// the buttons stay at the top, the settings scroll
	auto top = new QHBoxLayout();
	start_ = new QPushButton("START");
	ptt_ = new QPushButton("PTT");
	start_->setMinimumHeight(34);
	ptt_->setMinimumHeight(34);
	ptt_->setCheckable(true);
	top->addWidget(start_);
	top->addWidget(ptt_);
	outer->addLayout(top);

	auto glay = new QHBoxLayout();
	glay->addWidget(new QLabel("Power"));
	gain_slider_ = new QSlider(Qt::Horizontal);
	gain_slider_->setRange(-890, 0);   // tenths of a dB
	glay->addWidget(gain_slider_, 1);
	gain_ = new QDoubleSpinBox();
	gain_->setRange(-89, 0);
	gain_->setDecimals(1);
	gain_->setSingleStep(0.5);
	gain_->setSuffix(" dB");
	glay->addWidget(gain_);
	outer->addLayout(glay);

	status_ = new QLabel("Stopped");
	status_->setWordWrap(true);
	outer->addWidget(status_);

	auto scroll = new QScrollArea();
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	auto inner = new QWidget();
	auto v = new QVBoxLayout(inner);
	v->setContentsMargins(0, 0, 0, 0);
	scroll->setWidget(inner);
	outer->addWidget(scroll, 1);

	// --- radio
	auto gRadio = new QGroupBox("Radio");
	auto fr = new QFormLayout(gRadio);
	radio_ = new QComboBox();
	radio_->addItem("Pluto, F5OEO firmware", (int)RadioType::PlutoF5oeo);
	radio_->addItem("UDP stream only", (int)RadioType::UdpOnly);
	host_ = new QLineEdit();
	freq_ = new QDoubleSpinBox();
	freq_->setRange(30, 6000);
	freq_->setDecimals(3);
	freq_->setSuffix(" MHz");
	limit_ = new QDoubleSpinBox();
	limit_->setRange(-89, 0);
	limit_->setDecimals(1);
	limit_->setSuffix(" dB");
	limit_->setToolTip("The power control never goes above this (protects your PA).");
	fr->addRow("Radio", radio_);
	fr->addRow("Address", host_);
	fr->addRow("Frequency", freq_);
	fr->addRow("Power limit", limit_);
	v->addWidget(gRadio);

	// --- signal
	auto gSig = new QGroupBox("Signal");
	auto fs = new QFormLayout(gSig);
	standard_ = new QComboBox();
	standard_->addItems({"DVB-S2", "DVB-S"});
	constel_ = new QComboBox();
	constel_->addItems({"qpsk", "8psk", "16apsk", "32apsk"});
	sr_ = new QComboBox();
	for (int s : symbol_rates())
		sr_->addItem(QString("%1 KS").arg(s), s);
	sr_->setEditable(true);
	fec_ = new QComboBox();
	pilots_ = new QCheckBox("Pilots");
	frames_ = new QComboBox();
	frames_->addItems({"Long frames", "Short frames"});
	rolloff_ = new QComboBox();
	rolloff_->addItem("0.20", 0.20);
	rolloff_->addItem("0.15", 0.15);
	fs->addRow("Standard", standard_);
	fs->addRow("Modulation", constel_);
	fs->addRow("Symbol rate", sr_);
	fs->addRow("FEC", fec_);
	fs->addRow("", pilots_);
	fs->addRow("Frames", frames_);
	fs->addRow("Roll-off", rolloff_);
	v->addWidget(gSig);

	// --- picture and sound
	auto gEnc = new QGroupBox("Picture and sound");
	auto fe = new QFormLayout(gEnc);
	encoder_ = new QComboBox();
	for (auto &enc : Engine::video_encoders())
		encoder_->addItem(QString::fromStdString(enc.second), QString::fromStdString(enc.first));
	size_ = new QComboBox();
	for (auto &s : kSizes)
		size_->addItem(s.label);
	fps_ = new QComboBox();
	fps_->addItem("OBS frame rate", 1);
	fps_->addItem("Half", 2);
	fps_->addItem("Third", 3);
	fps_->addItem("Quarter", 4);
	keyint_ = new QSpinBox();
	keyint_->setRange(1, 20);
	keyint_->setSuffix(" s");
	audio_ = new QSpinBox();
	audio_->setRange(16, 192);
	audio_->setSingleStep(8);
	audio_->setSuffix(" kbit/s");
	lips_ = new QSpinBox();
	lips_->setRange(-500, 500);
	lips_->setSingleStep(10);
	lips_->setSuffix(" ms");
	lips_->setToolTip("Lip sync: plus delays the sound, minus brings it forward. Works while on air.");
	fe->addRow("Encoder", encoder_);
	fe->addRow("Size", size_);
	fe->addRow("Frame rate", fps_);
	fe->addRow("Keyframe every", keyint_);
	fe->addRow("Sound", audio_);
	fe->addRow("Lip sync", lips_);
	v->addWidget(gEnc);

	// --- station
	auto gSt = new QGroupBox("Station");
	auto ft = new QFormLayout(gSt);
	call_ = new QLineEdit();
	provider_ = new QLineEdit();
	ft->addRow("Callsign", call_);
	ft->addRow("Provider", provider_);
	v->addWidget(gSt);

	rates_ = new QLabel();
	rates_->setWordWrap(true);
	v->addWidget(rates_);

	log_ = new QPlainTextEdit();
	log_->setReadOnly(true);
	log_->setMaximumBlockCount(300);
	log_->setMinimumHeight(110);
	v->addWidget(log_);
	v->addStretch(1);

	// --- wiring
	connect(start_, &QPushButton::clicked, this, &Dock::on_start);
	connect(ptt_, &QPushButton::clicked, this, &Dock::on_ptt);
	auto changed = [this] {
		if (loading_)
			return;
		from_form();
		update_rates();
		save_settings();
	};
	for (QComboBox *c : {radio_, constel_, frames_, rolloff_, encoder_, size_, fps_})
		connect(c, &QComboBox::currentIndexChanged, this, changed);
	connect(standard_, &QComboBox::currentIndexChanged, this, [this, changed] {
		constel_->setEnabled(standard_->currentIndex() == 0);
		if (!loading_)
			refill_fec();
		changed();
	});
	connect(constel_, &QComboBox::currentIndexChanged, this, [this] {
		if (!loading_)
			refill_fec();
	});
	connect(fec_, &QComboBox::currentIndexChanged, this, changed);
	connect(sr_, &QComboBox::currentTextChanged, this, changed);
	connect(pilots_, &QCheckBox::toggled, this, changed);
	for (QLineEdit *l : {host_, call_, provider_})
		connect(l, &QLineEdit::editingFinished, this, changed);
	for (QSpinBox *s : {audio_, keyint_})
		connect(s, &QSpinBox::valueChanged, this, changed);
	connect(lips_, &QSpinBox::valueChanged, this, [this, changed](int ms) {
		Engine::get().set_lip_sync_ms(ms);
		changed();
	});
	connect(limit_, &QDoubleSpinBox::valueChanged, this, [this, changed](double lim) {
		if (gain_->value() > lim)
			gain_->setValue(lim);
		changed();
	});
	connect(freq_, &QDoubleSpinBox::editingFinished, this, [this, changed] {
		changed();
		Engine::get().set_frequency(cfg_.freq_mhz);
	});
	connect(gain_slider_, &QSlider::valueChanged, this, [this](int t) {
		if (!loading_)
			gain_->setValue(t / 10.0);
	});
	connect(gain_, &QDoubleSpinBox::valueChanged, this, [this, changed](double db) {
		if (db > limit_->value()) {
			gain_->setValue(limit_->value());
			return;
		}
		bool was = gain_slider_->blockSignals(true);
		gain_slider_->setValue((int)std::lround(db * 10));
		gain_slider_->blockSignals(was);
		changed();
		Engine::get().set_gain(db);
	});
}

static std::string settings_path()
{
	char *dir = obs_module_config_path("");
	if (dir) {
		os_mkdirs(dir);
		bfree(dir);
	}
	char *p = obs_module_config_path("settings.json");
	std::string s = p ? p : "";
	bfree(p);
	return s;
}

void Dock::load_settings()
{
	obs_data_t *d = obs_data_create_from_json_file_safe(settings_path().c_str(), "bak");
	if (d) {
		cfg_.load(d);
		obs_data_release(d);
	}
}

void Dock::save_settings()
{
	obs_data_t *d = obs_data_create();
	cfg_.save(d);
	obs_data_save_json_safe(d, settings_path().c_str(), "tmp", "bak");
	obs_data_release(d);
}

void Dock::refill_fec()
{
	bool was = loading_;
	loading_ = true;
	QString keep = fec_->currentText();
	if (keep.isEmpty())
		keep = QString::fromStdString(cfg_.fec);
	fec_->clear();
	bool s2 = standard_->currentIndex() == 0;
	for (auto &f : fec_list(s2, s2 ? constel_->currentText().toStdString() : "qpsk"))
		fec_->addItem(QString::fromStdString(f));
	int i = fec_->findText(keep);
	fec_->setCurrentIndex(i >= 0 ? i : 0);
	loading_ = was;
	if (!loading_) {
		from_form();
		update_rates();
		save_settings();
	}
}

void Dock::to_form()
{
	loading_ = true;
	radio_->setCurrentIndex(radio_->findData((int)cfg_.radio));
	host_->setText(QString::fromStdString(cfg_.host));
	freq_->setValue(cfg_.freq_mhz);
	limit_->setValue(cfg_.gain_limit_db);
	gain_->setValue(std::min(cfg_.gain_db, cfg_.gain_limit_db));
	gain_slider_->setValue((int)std::lround(gain_->value() * 10));
	standard_->setCurrentIndex(cfg_.dvbs2 ? 0 : 1);
	constel_->setEnabled(cfg_.dvbs2);
	int ci = constel_->findText(QString::fromStdString(cfg_.constel));
	constel_->setCurrentIndex(ci >= 0 ? ci : 0);
	int si = sr_->findData(cfg_.sr_ks);
	if (si >= 0)
		sr_->setCurrentIndex(si);
	else
		sr_->setEditText(QString("%1 KS").arg(cfg_.sr_ks));
	fec_->clear();
	for (auto &f : fec_list(cfg_.dvbs2, cfg_.dvbs2 ? cfg_.constel : "qpsk"))
		fec_->addItem(QString::fromStdString(f));
	int fi = fec_->findText(QString::fromStdString(cfg_.fec));
	fec_->setCurrentIndex(fi >= 0 ? fi : 0);
	pilots_->setChecked(cfg_.pilots);
	frames_->setCurrentIndex(cfg_.short_frames ? 1 : 0);
	rolloff_->setCurrentIndex(cfg_.rolloff < 0.175 ? 1 : 0);
	int ei = encoder_->findData(QString::fromStdString(cfg_.video_encoder));
	if (ei < 0)
		ei = encoder_->findData(QString("obs_x264"));
	encoder_->setCurrentIndex(ei >= 0 ? ei : 0);
	int zi = 3;
	for (int i = 0; i < (int)(sizeof(kSizes) / sizeof(kSizes[0])); i++)
		if (kSizes[i].w == cfg_.width && kSizes[i].h == cfg_.height)
			zi = i;
	size_->setCurrentIndex(zi);
	int pi = fps_->findData(cfg_.fps_divisor);
	fps_->setCurrentIndex(pi >= 0 ? pi : 0);
	keyint_->setValue(cfg_.keyint_s);
	audio_->setValue(cfg_.audio_kbps);
	call_->setText(QString::fromStdString(cfg_.callsign));
	provider_->setText(QString::fromStdString(cfg_.provider));
	loading_ = false;
}

void Dock::from_form()
{
	cfg_.radio = (RadioType)radio_->currentData().toInt();
	cfg_.host = host_->text().trimmed().toStdString();
	cfg_.freq_mhz = freq_->value();
	cfg_.gain_limit_db = limit_->value();
	cfg_.gain_db = gain_->value();
	cfg_.dvbs2 = standard_->currentIndex() == 0;
	cfg_.constel = cfg_.dvbs2 ? constel_->currentText().toStdString() : "qpsk";
	QString srt = sr_->currentText();
	srt.remove("KS", Qt::CaseInsensitive);
	int sr = srt.trimmed().toInt();
	if (sr >= 25 && sr <= 8000)
		cfg_.sr_ks = sr;
	if (!fec_->currentText().isEmpty())
		cfg_.fec = fec_->currentText().toStdString();
	cfg_.pilots = pilots_->isChecked();
	cfg_.short_frames = frames_->currentIndex() == 1;
	cfg_.rolloff = rolloff_->currentData().toDouble();
	cfg_.video_encoder = encoder_->currentData().toString().toStdString();
	int zi = size_->currentIndex();
	if (zi >= 0) {
		cfg_.width = kSizes[zi].w;
		cfg_.height = kSizes[zi].h;
	}
	cfg_.fps_divisor = fps_->currentData().toInt();
	cfg_.keyint_s = keyint_->value();
	cfg_.audio_kbps = audio_->value();
	cfg_.callsign = call_->text().trimmed().toUpper().toStdString();
	cfg_.provider = provider_->text().trimmed().toStdString();
}

void Dock::update_rates()
{
	double ts = ts_bitrate_k(cfg_);
	double vid = video_budget_k(cfg_, ts);
	rates_->setText(QString("Channel %1 kbit/s, video %2 kbit/s, sound %3 kbit/s")
				.arg(ts, 0, 'f', 1)
				.arg((int)vid)
				.arg(cfg_.audio_kbps));
}

void Dock::add_log(const QString &s)
{
	log_->appendPlainText(QDateTime::currentDateTime().toString("HH:mm:ss  ") + s);
}

void Dock::on_start()
{
	auto &e = Engine::get();
	if (e.state() == Engine::State::Stopped) {
		from_form();
		save_settings();
		if (cfg_.callsign.empty()) {
			add_log("Enter your callsign first.");
			return;
		}
		e.set_lip_sync_ms(lips_->value());
		e.start(cfg_);
	} else {
		e.stop();
	}
}

void Dock::on_ptt()
{
	auto &e = Engine::get();
	e.set_ptt(!e.ptt());
	refresh_state();
}

void Dock::refresh_state()
{
	auto &e = Engine::get();
	auto st = e.state();
	bool running = st == Engine::State::Running;
	bool stopped = st == Engine::State::Stopped;
	start_->setText(stopped ? "START" : st == Engine::State::Starting ? "STARTING..." : running ? "STOP" : "STOPPING...");
	start_->setStyleSheet(stopped ? kStartStyle : kStopStyle);
	start_->setEnabled(stopped || running);
	ptt_->setEnabled(running && e.supports_ptt());
	ptt_->setChecked(e.ptt());
	ptt_->setText(e.ptt() ? "ON AIR" : "PTT");
	ptt_->setStyleSheet(e.ptt() ? kPttOn : kPttOff);
	// what can't change while running
	for (QWidget *w : std::initializer_list<QWidget *>{radio_, host_, standard_, constel_, sr_, fec_, pilots_, frames_, rolloff_,
							   encoder_, size_, fps_, keyint_, audio_, call_, provider_})
		w->setEnabled(stopped);
	if (stopped)
		constel_->setEnabled(standard_->currentIndex() == 0);
	if (stopped)
		status_->setText("Stopped");
}

void Dock::on_tick()
{
	auto &e = Engine::get();
	if (e.state() != Engine::State::Running)
		return;
	auto s = e.stats();
	double pad = s.packets ? 100.0 * s.nulls / s.packets : 0;
	status_->setText(QString("%1  |  video %2 + sound %3 kbit/s of %4  |  padding %5 %  |  buffer %6 ms%7")
				 .arg(e.ptt() ? "ON AIR" : "Muted")
				 .arg((int)s.video_kbps)
				 .arg((int)s.audio_kbps)
				 .arg(e.ts_k(), 0, 'f', 0)
				 .arg(pad, 0, 'f', 0)
				 .arg((int)s.queue_ms)
				 .arg(s.late ? QString("  |  late %1").arg(s.late) : QString()));
}

} // namespace datvtx
