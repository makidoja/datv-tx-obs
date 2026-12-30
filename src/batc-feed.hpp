// DATV-TX for OBS - the BATC QO-100 wideband spectrum feed (wss://eshail.batc.org.uk/wb/fft)
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace datvtx {

class BatcFeed {
public:
	using OnFrame = std::function<void(std::vector<uint16_t> &&)>;
	using OnStatus = std::function<void(const std::string &)>;   // "" = connected

	~BatcFeed() { stop(); }
	void start(OnFrame frame, OnStatus status);
	void stop();
	bool running() const { return running_; }

private:
	void run();
	bool session();   // one connection; false when it failed
	std::thread thread_;
	std::atomic<bool> running_{false};
	OnFrame on_frame_;
	OnStatus on_status_;
	void *closer_ = nullptr;   // the open handle, so stop() can break a blocking read
};

} // namespace datvtx
