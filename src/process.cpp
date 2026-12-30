// DATV-TX for OBS - a child process with pipes, and USB serial port lookup
// SPDX-License-Identifier: GPL-3.0-or-later
#include "process.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <setupapi.h>
#include <devguid.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fstream>
#endif

namespace datvtx {

#ifdef _WIN32

static std::wstring widen(const std::string &s)
{
	if (s.empty())
		return std::wstring();
	int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
	std::wstring w(n, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
	return w;
}

static std::wstring quote(const std::wstring &a)
{
	if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos)
		return a;
	std::wstring q = L"\"";
	size_t bs = 0;
	for (wchar_t c : a) {
		if (c == L'\\') {
			bs++;
			continue;
		}
		if (c == L'"')
			q.append(bs * 2 + 1, L'\\');
		else
			q.append(bs, L'\\');
		bs = 0;
		q.push_back(c);
	}
	q.append(bs * 2, L'\\');
	q.push_back(L'"');
	return q;
}

bool ChildProcess::start(const std::string &exe, const std::vector<std::string> &args, const std::string &dir, OnLine on_line, std::string &err)
{
	kill();
	on_line_ = std::move(on_line);
	SECURITY_ATTRIBUTES sa = {sizeof(sa), nullptr, TRUE};
	HANDLE in_r, in_w, out_r, out_w;
	if (!CreatePipe(&in_r, &in_w, &sa, 0) || !CreatePipe(&out_r, &out_w, &sa, 0)) {
		err = "pipe failed";
		return false;
	}
	SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
	SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
	std::wstring cmd = quote(widen(exe));
	for (auto &a : args)
		cmd += L" " + quote(widen(a));
	STARTUPINFOW si = {};
	si.cb = sizeof(si);
	si.dwFlags = STARTF_USESTDHANDLES;
	si.hStdInput = in_r;
	si.hStdOutput = out_w;
	si.hStdError = out_w;
	PROCESS_INFORMATION pi = {};
	std::wstring wdir = widen(dir);
	BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, wdir.empty() ? nullptr : wdir.c_str(), &si, &pi);
	CloseHandle(in_r);
	CloseHandle(out_w);
	if (!ok) {
		err = "could not start " + exe + " (error " + std::to_string(GetLastError()) + ")";
		CloseHandle(in_w);
		CloseHandle(out_r);
		return false;
	}
	CloseHandle(pi.hThread);
	proc_ = pi.hProcess;
	in_w_ = in_w;
	out_r_ = out_r;
	thread_ = std::thread([this] { reader(); });
	return true;
}

void ChildProcess::reader()
{
	std::string line;
	char buf[1024];
	for (;;) {
		DWORD got = 0;
		if (!ReadFile((HANDLE)out_r_, buf, sizeof(buf), &got, nullptr) || got == 0)
			break;
		for (DWORD i = 0; i < got; i++) {
			if (buf[i] == '\n') {
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				if (on_line_)
					on_line_(line);
				line.clear();
			} else {
				line.push_back(buf[i]);
			}
		}
	}
	if (!line.empty() && on_line_)
		on_line_(line);
}

bool ChildProcess::write_line(const std::string &s)
{
	std::lock_guard<std::mutex> l(m_);
	if (!in_w_)
		return false;
	std::string t = s + "\n";
	DWORD put = 0;
	return WriteFile((HANDLE)in_w_, t.data(), (DWORD)t.size(), &put, nullptr) && put == t.size();
}

bool ChildProcess::running()
{
	return proc_ && WaitForSingleObject((HANDLE)proc_, 0) == WAIT_TIMEOUT;
}

void ChildProcess::stop(int ms)
{
	{
		std::lock_guard<std::mutex> l(m_);
		if (in_w_) {
			DWORD put;
			WriteFile((HANDLE)in_w_, "quit\n", 5, &put, nullptr);
			CloseHandle((HANDLE)in_w_);
			in_w_ = nullptr;
		}
	}
	if (proc_ && WaitForSingleObject((HANDLE)proc_, (DWORD)ms) == WAIT_TIMEOUT)
		TerminateProcess((HANDLE)proc_, 1);
	close_handles();
}

void ChildProcess::kill()
{
	if (proc_ && WaitForSingleObject((HANDLE)proc_, 0) == WAIT_TIMEOUT)
		TerminateProcess((HANDLE)proc_, 1);
	{
		std::lock_guard<std::mutex> l(m_);
		if (in_w_)
			CloseHandle((HANDLE)in_w_);
		in_w_ = nullptr;
	}
	close_handles();
}

void ChildProcess::close_handles()
{
	if (thread_.joinable())
		thread_.join();   // the pipe closes when the process has gone
	if (out_r_)
		CloseHandle((HANDLE)out_r_);
	if (proc_)
		CloseHandle((HANDLE)proc_);
	out_r_ = proc_ = nullptr;
}

std::string find_usb_serial(const std::string &vid, const std::string &pid)
{
	std::string want = "VID_" + vid + "&PID_" + pid;
	std::transform(want.begin(), want.end(), want.begin(), ::toupper);
	HDEVINFO set = SetupDiGetClassDevsW(&GUID_DEVCLASS_PORTS, nullptr, nullptr, DIGCF_PRESENT);
	if (set == INVALID_HANDLE_VALUE)
		return "";
	std::string found;
	SP_DEVINFO_DATA d = {sizeof(d)};
	for (DWORD i = 0; found.empty() && SetupDiEnumDeviceInfo(set, i, &d); i++) {
		char id[1024] = {};
		if (!SetupDiGetDeviceInstanceIdA(set, &d, id, sizeof(id), nullptr))
			continue;
		std::string s = id;
		std::transform(s.begin(), s.end(), s.begin(), ::toupper);
		if (s.find(want) == std::string::npos)
			continue;
		HKEY k = SetupDiOpenDevRegKey(set, &d, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
		if (k == INVALID_HANDLE_VALUE)
			continue;
		char name[64] = {};
		DWORD len = sizeof(name), type = 0;
		if (RegQueryValueExA(k, "PortName", nullptr, &type, (LPBYTE)name, &len) == ERROR_SUCCESS && type == REG_SZ)
			found = name;
		RegCloseKey(k);
	}
	SetupDiDestroyDeviceInfoList(set);
	return found;
}

#else

bool ChildProcess::start(const std::string &exe, const std::vector<std::string> &args, const std::string &dir, OnLine on_line, std::string &err)
{
	kill();
	on_line_ = std::move(on_line);
	int in[2], out[2];
	if (pipe(in) != 0 || pipe(out) != 0) {
		err = "pipe failed";
		return false;
	}
	pid_t p = fork();
	if (p < 0) {
		err = "fork failed";
		return false;
	}
	if (p == 0) {
		dup2(in[0], 0);
		dup2(out[1], 1);
		dup2(out[1], 2);
		for (int fd = 3; fd < 1024; fd++)
			close(fd);
		if (!dir.empty() && chdir(dir.c_str()) != 0) {
		}
		std::vector<char *> av;
		av.push_back(const_cast<char *>(exe.c_str()));
		for (auto &a : args)
			av.push_back(const_cast<char *>(a.c_str()));
		av.push_back(nullptr);
		execv(exe.c_str(), av.data());
		_exit(127);
	}
	close(in[0]);
	close(out[1]);
	signal(SIGPIPE, SIG_IGN);
	pid_ = p;
	in_w_ = in[1];
	out_r_ = out[0];
	thread_ = std::thread([this] { reader(); });
	return true;
}

void ChildProcess::reader()
{
	std::string line;
	char buf[1024];
	for (;;) {
		ssize_t got = read(out_r_, buf, sizeof(buf));
		if (got <= 0)
			break;
		for (ssize_t i = 0; i < got; i++) {
			if (buf[i] == '\n') {
				if (on_line_)
					on_line_(line);
				line.clear();
			} else {
				line.push_back(buf[i]);
			}
		}
	}
	if (!line.empty() && on_line_)
		on_line_(line);
}

bool ChildProcess::write_line(const std::string &s)
{
	std::lock_guard<std::mutex> l(m_);
	if (in_w_ < 0)
		return false;
	std::string t = s + "\n";
	return write(in_w_, t.data(), t.size()) == (ssize_t)t.size();
}

bool ChildProcess::running()
{
	if (pid_ <= 0)
		return false;
	int st;
	pid_t r = waitpid(pid_, &st, WNOHANG);
	if (r == pid_)
		pid_ = -1;   // reaped: never signal that number again
	return r == 0;
}

void ChildProcess::stop(int ms)
{
	{
		std::lock_guard<std::mutex> l(m_);
		if (in_w_ >= 0) {
			if (write(in_w_, "quit\n", 5) < 0) {
			}
			close(in_w_);
			in_w_ = -1;
		}
	}
	if (pid_ > 0) {
		int st;
		for (int i = 0; i < ms / 20; i++) {
			if (waitpid(pid_, &st, WNOHANG) == pid_) {
				pid_ = -1;
				break;
			}
			usleep(20000);
		}
	}
	kill();
}

void ChildProcess::kill()
{
	if (pid_ > 0) {
		::kill(pid_, SIGKILL);
		int st;
		waitpid(pid_, &st, 0);
		pid_ = -1;
	}
	{
		std::lock_guard<std::mutex> l(m_);
		if (in_w_ >= 0)
			close(in_w_);
		in_w_ = -1;
	}
	close_handles();
}

void ChildProcess::close_handles()
{
	if (thread_.joinable())
		thread_.join();
	if (out_r_ >= 0)
		close(out_r_);
	out_r_ = -1;
}

static std::string read_line(const std::string &path)
{
	std::ifstream f(path);
	std::string s;
	std::getline(f, s);
	return s;
}

std::string find_usb_serial(const std::string &vid, const std::string &pid)
{
	auto lower = [](std::string s) {
		std::transform(s.begin(), s.end(), s.begin(), ::tolower);
		return s;
	};
	DIR *d = opendir("/sys/class/tty");
	if (!d)
		return "";
	std::string found;
	while (dirent *e = readdir(d)) {
		std::string n = e->d_name;
		if (n.rfind("ttyACM", 0) != 0 && n.rfind("ttyUSB", 0) != 0)
			continue;
		// /sys/class/tty/ttyACM0/device -> the USB interface; its parent has idVendor/idProduct
		std::string base = "/sys/class/tty/" + n + "/device/../";
		if (lower(read_line(base + "idVendor")) == lower(vid) && lower(read_line(base + "idProduct")) == lower(pid)) {
			found = "/dev/" + n;
			break;
		}
	}
	closedir(d);
	return found;
}

#endif

bool ChildProcess::run(const std::string &exe, const std::vector<std::string> &args, const std::string &dir, int ms, std::string &output, std::string &err)
{
	ChildProcess p;
	std::mutex m;
	std::string out;
	if (!p.start(exe, args, dir, [&](const std::string &l) {
		    std::lock_guard<std::mutex> g(m);
		    out += l + "\n";
	    }, err))
		return false;
	auto t0 = std::chrono::steady_clock::now();
	while (p.running() && std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(ms))
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	p.kill();
	std::lock_guard<std::mutex> g(m);
	output = out;
	return true;
}

} // namespace datvtx
