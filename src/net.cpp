// DATV-TX for OBS - small socket helpers
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net.hpp"

#include <cstring>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
typedef int socklen_t;
#define CLOSESOCK closesocket
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#define CLOSESOCK ::close
#endif

namespace datvtx {

bool net_init()
{
#ifdef _WIN32
	static bool done = false;
	if (!done) {
		WSADATA w;
		if (WSAStartup(MAKEWORD(2, 2), &w) != 0)
			return false;
		done = true;
	}
#endif
	return true;
}

static bool resolve(const std::string &host, int port, int socktype, sockaddr_storage &out, int &len, std::string &err)
{
	addrinfo hints = {}, *res = nullptr;
	hints.ai_family = AF_INET;
	hints.ai_socktype = socktype;
	std::string p = std::to_string(port);
	if (getaddrinfo(host.c_str(), p.c_str(), &hints, &res) != 0 || !res) {
		err = "can't find " + host;
		return false;
	}
	memcpy(&out, res->ai_addr, res->ai_addrlen);
	len = (int)res->ai_addrlen;
	freeaddrinfo(res);
	return true;
}

// ------------------------------------------------------------------ UDP

UdpSender::~UdpSender()
{
	close();
}

bool UdpSender::open(const std::string &host, int port, std::string &err)
{
	close();
	net_init();
	sockaddr_storage a;
	int len = 0;
	if (!resolve(host, port, SOCK_DGRAM, a, len, err))
		return false;
	auto s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#ifdef _WIN32
	if (s == INVALID_SOCKET) {
#else
	if (s < 0) {
#endif
		err = "no UDP socket";
		return false;
	}
	int buf = 4 * 1024 * 1024;
	setsockopt(s, SOL_SOCKET, SO_SNDBUF, (const char *)&buf, sizeof(buf));
	sock_ = (intptr_t)s;
	memcpy(addr_, &a, (size_t)len < sizeof(addr_) ? (size_t)len : sizeof(addr_));
	addr_len_ = len;
	return true;
}

bool UdpSender::send(const uint8_t *data, size_t len)
{
	if (sock_ == -1)
		return false;
	return ::sendto((decltype(::socket(0, 0, 0)))sock_, (const char *)data, (int)len, 0, (const sockaddr *)addr_,
			(socklen_t)addr_len_) == (int)len;
}

void UdpSender::close()
{
	if (sock_ != -1)
		CLOSESOCK((decltype(::socket(0, 0, 0)))sock_);
	sock_ = -1;
}

// ------------------------------------------------------------------ TCP

TcpConn::~TcpConn()
{
	close();
}

bool TcpConn::connect(const std::string &host, int port, int timeout_ms, std::string &err)
{
	close();
	net_init();
	sockaddr_storage a;
	int len = 0;
	if (!resolve(host, port, SOCK_STREAM, a, len, err))
		return false;
	auto s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#ifdef _WIN32
	if (s == INVALID_SOCKET) {
		err = "no TCP socket";
		return false;
	}
	u_long nb = 1;
	ioctlsocket(s, FIONBIO, &nb);
#else
	if (s < 0) {
		err = "no TCP socket";
		return false;
	}
	fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
	::connect(s, (const sockaddr *)&a, (socklen_t)len);
	fd_set w;
	FD_ZERO(&w);
	FD_SET(s, &w);
	timeval tv;
	tv.tv_sec = timeout_ms / 1000;
	tv.tv_usec = (timeout_ms % 1000) * 1000;
	int r = select((int)s + 1, nullptr, &w, nullptr, &tv);
	int soerr = 0;
	socklen_t sl = sizeof(soerr);
	if (r > 0)
		getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&soerr, &sl);
	if (r <= 0 || soerr != 0) {
		CLOSESOCK(s);
		err = r == 0 ? "no answer from " + host + ":" + std::to_string(port) : "can't connect to " + host + ":" + std::to_string(port);
		return false;
	}
#ifdef _WIN32
	nb = 0;
	ioctlsocket(s, FIONBIO, &nb);
#else
	fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) & ~O_NONBLOCK);
#endif
	int one = 1;
	setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof(one));
	sock_ = (intptr_t)s;
	return true;
}

bool TcpConn::send_all(const uint8_t *data, size_t len)
{
	if (sock_ == -1)
		return false;
	size_t done = 0;
	while (done < len) {
		int n = ::send((decltype(::socket(0, 0, 0)))sock_, (const char *)data + done, (int)(len - done), 0);
		if (n <= 0)
			return false;
		done += (size_t)n;
	}
	return true;
}

int TcpConn::recv_some(uint8_t *data, size_t len, int timeout_ms)
{
	if (sock_ == -1)
		return -1;
	auto s = (decltype(::socket(0, 0, 0)))sock_;
	fd_set r;
	FD_ZERO(&r);
	FD_SET(s, &r);
	timeval tv;
	tv.tv_sec = timeout_ms / 1000;
	tv.tv_usec = (timeout_ms % 1000) * 1000;
	int k = select((int)s + 1, &r, nullptr, nullptr, &tv);
	if (k == 0)
		return 0;
	if (k < 0)
		return -1;
	int n = ::recv(s, (char *)data, (int)len, 0);
	return n > 0 ? n : -1;
}

void TcpConn::close()
{
	if (sock_ != -1)
		CLOSESOCK((decltype(::socket(0, 0, 0)))sock_);
	sock_ = -1;
}

} // namespace datvtx
