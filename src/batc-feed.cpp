// DATV-TX for OBS - the BATC QO-100 wideband spectrum feed
// Windows: WinHTTP's own WebSocket client (TLS by Windows; Qt's TLS isn't shipped with OBS for Windows).
// Linux: Qt's QSslSocket (the system's Qt has TLS) with a small WebSocket client.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "batc-feed.hpp"

#include <chrono>
#include <cstring>
#include <mutex>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#else
#include <QByteArray>
#include <QRandomGenerator>
#include <QSslSocket>
#endif

namespace datvtx {

static const char *kHost = "eshail.batc.org.uk";
static const char *kPath = "/wb/fft";
static const char *kProtocol = "fft_m0dtslivetune";

static std::mutex g_close_m;

void BatcFeed::start(OnFrame frame, OnStatus status)
{
	if (running_)
		return;
	on_frame_ = std::move(frame);
	on_status_ = std::move(status);
	running_ = true;
	thread_ = std::thread([this] { run(); });
}

void BatcFeed::stop()
{
	if (!running_ && !thread_.joinable())
		return;
	running_ = false;
#ifdef _WIN32
	{
		std::lock_guard<std::mutex> l(g_close_m);
		if (closer_)
			WinHttpCloseHandle((HINTERNET)closer_);   // breaks the blocking receive
		closer_ = nullptr;
	}
#endif
	if (thread_.joinable())
		thread_.join();
}

void BatcFeed::run()
{
	while (running_) {
		if (!session() && running_)
			on_status_("BATC spectrum unavailable - retrying...");
		for (int i = 0; i < 50 && running_; i++)
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
	}
}

static void deliver(const std::vector<uint8_t> &msg, const BatcFeed::OnFrame &cb)
{
	if (msg.size() < 16)
		return;
	std::vector<uint16_t> d(msg.size() / 2);
	for (size_t i = 0; i < d.size(); i++)
		d[i] = (uint16_t)(msg[2 * i] | (msg[2 * i + 1] << 8));
	cb(std::move(d));
}

#ifdef _WIN32

bool BatcFeed::session()
{
	HINTERNET s = WinHttpOpen(L"DATV-TX for OBS", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if (!s)
		return false;
	WinHttpSetTimeouts(s, 5000, 5000, 5000, 15000);
	HINTERNET c = WinHttpConnect(s, L"eshail.batc.org.uk", INTERNET_DEFAULT_HTTPS_PORT, 0);
	HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", L"/wb/fft", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
	HINTERNET ws = nullptr;
	bool ok = false;
	if (r && WinHttpSetOption(r, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0) &&
	    WinHttpAddRequestHeaders(r, L"Sec-WebSocket-Protocol: fft_m0dtslivetune", (DWORD)-1L, WINHTTP_ADDREQ_FLAG_ADD) &&
	    WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr)) {
		ws = WinHttpWebSocketCompleteUpgrade(r, 0);
	}
	if (r)
		WinHttpCloseHandle(r);
	if (ws) {
		{
			std::lock_guard<std::mutex> l(g_close_m);
			closer_ = ws;
		}
		on_status_("");
		std::vector<uint8_t> msg, buf(65536);
		while (running_) {
			DWORD got = 0;
			WINHTTP_WEB_SOCKET_BUFFER_TYPE type;
			DWORD e = WinHttpWebSocketReceive(ws, buf.data(), (DWORD)buf.size(), &got, &type);
			if (e != NO_ERROR || type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE)
				break;
			msg.insert(msg.end(), buf.begin(), buf.begin() + got);
			if (type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE) {
				deliver(msg, on_frame_);
				msg.clear();
				ok = true;
			} else if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) {
				msg.clear();
			}
			if (msg.size() > 4 * 1024 * 1024)
				msg.clear();
		}
		std::lock_guard<std::mutex> l(g_close_m);
		if (closer_)
			WinHttpCloseHandle(ws);
		closer_ = nullptr;
	}
	if (c)
		WinHttpCloseHandle(c);
	WinHttpCloseHandle(s);
	(void)kHost;
	(void)kPath;
	(void)kProtocol;
	return ok;
}

#else

static bool read_exact(QSslSocket &sock, std::atomic<bool> &running, uint8_t *out, qint64 n)
{
	qint64 have = 0;
	int idle = 0;
	while (have < n && running) {
		if (sock.bytesAvailable() == 0) {
			if (!sock.waitForReadyRead(500)) {
				if (sock.state() != QAbstractSocket::ConnectedState || ++idle > 30)   // 15 s without data
					return false;
				continue;
			}
			idle = 0;
		}
		qint64 r = sock.read((char *)out + have, n - have);
		if (r < 0)
			return false;
		have += r;
	}
	return have == n;
}

static void send_frame(QSslSocket &sock, uint8_t opcode, const QByteArray &payload)
{
	QByteArray f;
	f.append((char)(0x80 | opcode));
	int n = (int)payload.size();
	if (n < 126) {
		f.append((char)(0x80 | n));
	} else {
		f.append((char)(0x80 | 126));
		f.append((char)(n >> 8));
		f.append((char)n);
	}
	quint32 key = QRandomGenerator::global()->generate();
	uint8_t k[4] = {(uint8_t)(key >> 24), (uint8_t)(key >> 16), (uint8_t)(key >> 8), (uint8_t)key};
	f.append((const char *)k, 4);
	for (int i = 0; i < n; i++)
		f.append((char)(payload[i] ^ k[i % 4]));
	sock.write(f);
	sock.flush();
}

bool BatcFeed::session()
{
	if (!QSslSocket::supportsSsl()) {
		on_status_("BATC spectrum: this OBS's Qt has no TLS");
		return false;
	}
	QSslSocket sock;
	sock.connectToHostEncrypted(kHost, 443);
	if (!sock.waitForEncrypted(10000))
		return false;
	QByteArray key(16, 0);
	for (auto &b : key)
		b = (char)QRandomGenerator::global()->bounded(256);
	QByteArray req = QByteArray("GET ") + kPath + " HTTP/1.1\r\nHost: " + kHost +
			 "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " + key.toBase64() +
			 "\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: " + kProtocol + "\r\nUser-Agent: DATV-TX for OBS\r\n\r\n";
	sock.write(req);
	sock.flush();
	// the response headers
	QByteArray head;
	while (running_ && !head.contains("\r\n\r\n")) {
		uint8_t ch;
		if (!read_exact(sock, running_, &ch, 1) || head.size() > 16384)
			return false;
		head.append((char)ch);
	}
	if (!head.startsWith("HTTP/1.1 101"))
		return false;
	on_status_("");
	bool ok = false;
	std::vector<uint8_t> msg;
	while (running_) {
		uint8_t h[2];
		if (!read_exact(sock, running_, h, 2))
			break;
		bool fin = h[0] & 0x80;
		int op = h[0] & 0x0F;
		uint64_t len = h[1] & 0x7F;
		if (len == 126) {
			uint8_t e[2];
			if (!read_exact(sock, running_, e, 2))
				break;
			len = (e[0] << 8) | e[1];
		} else if (len == 127) {
			uint8_t e[8];
			if (!read_exact(sock, running_, e, 8))
				break;
			len = 0;
			for (int i = 0; i < 8; i++)
				len = (len << 8) | e[i];
		}
		uint8_t mask[4] = {0, 0, 0, 0};
		if ((h[1] & 0x80) && !read_exact(sock, running_, mask, 4))
			break;
		if (len > 8 * 1024 * 1024)
			break;
		std::vector<uint8_t> p((size_t)len);
		if (len && !read_exact(sock, running_, p.data(), (qint64)len))
			break;
		if (h[1] & 0x80)
			for (size_t i = 0; i < p.size(); i++)
				p[i] ^= mask[i % 4];
		if (op == 8)   // close
			break;
		if (op == 9) {   // ping
			send_frame(sock, 0x0A, QByteArray((const char *)p.data(), (int)p.size()));
			continue;
		}
		if (op == 0x0A)
			continue;
		if (op == 1 || op == 2)
			msg.clear();
		if (op == 0 || op == 1 || op == 2)
			msg.insert(msg.end(), p.begin(), p.end());
		if (fin && (op == 2 || op == 0)) {
			deliver(msg, on_frame_);
			msg.clear();
			ok = true;
		}
		if (msg.size() > 4 * 1024 * 1024)
			msg.clear();
	}
	sock.abort();
	return ok;
}

#endif

} // namespace datvtx
