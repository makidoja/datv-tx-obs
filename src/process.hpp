// DATV-TX for OBS - a child process with its stdin and stdout (the modulator helper)
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace datvtx {

class ChildProcess {
public:
	using OnLine = std::function<void(const std::string &)>;
	~ChildProcess() { kill(); }
	/// Starts exe with args; each line it prints (stdout and stderr) goes to on_line on a reader thread.
	bool start(const std::string &exe, const std::vector<std::string> &args, const std::string &dir, OnLine on_line, std::string &err);
	bool write_line(const std::string &s);
	/// Closes its stdin, waits up to ms for it to end, then kills it.
	void stop(int ms);
	void kill();
	bool running();
	/// Runs exe to the end (up to ms) and returns everything it printed.
	static bool run(const std::string &exe, const std::vector<std::string> &args, const std::string &dir, int ms, std::string &output, std::string &err);

private:
	void reader();
	void close_handles();
	OnLine on_line_;
	std::thread thread_;
	std::mutex m_;
#ifdef _WIN32
	void *proc_ = nullptr, *in_w_ = nullptr, *out_r_ = nullptr;
#else
	int pid_ = -1, in_w_ = -1, out_r_ = -1;
#endif
};

/// Serial port of the first USB device with this VID:PID (hex, e.g. "2E8A", "000A"), or "".
std::string find_usb_serial(const std::string &vid, const std::string &pid);

} // namespace datvtx
