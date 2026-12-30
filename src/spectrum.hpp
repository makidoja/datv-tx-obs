// DATV-TX for OBS - QO-100 wideband spectrum with the channel plan; click a channel to pick it
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "batc-feed.hpp"
#include "qo100.hpp"

#include <QWidget>

#include <mutex>
#include <vector>

namespace datvtx {

class Spectrum : public QWidget {
	Q_OBJECT
public:
	explicit Spectrum(QWidget *parent = nullptr);
	~Spectrum() override;
	void set_feed(bool on);
	bool feed_on() const { return feed_.running(); }
	/// The transmit channel: uplink MHz and KS; on air or not.
	void set_transmit(double uplink_mhz, int sr, bool on_air);
	double dbb() const { return dbb_; }
	QSize sizeHint() const override { return QSize(420, 150); }
	QSize minimumSizeHint() const override { return QSize(200, 110); }

signals:
	/// Downlink centre MHz, KS (0 = keep the symbol rate).
	void channel_picked(double downlink_mhz, int sr);
	void level_updated(double dbb);

protected:
	void paintEvent(QPaintEvent *) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void leaveEvent(QEvent *) override;
	void mousePressEvent(QMouseEvent *e) override;

private slots:
	void frame_arrived();

private:
	QRectF plot() const;
	QRectF row_rect(int row) const;
	QRectF slot_rect(const qo100::Slot &s) const;
	const qo100::Slot *slot_at(QPointF p) const;
	double x_of(double mhz) const;
	double mhz_of(double x) const;
	double level_y(double level) const;

	BatcFeed feed_;
	std::mutex m_;
	std::vector<uint16_t> pending_;
	bool have_pending_ = false;
	std::vector<uint16_t> fft_;
	qint64 last_frame_ms_ = 0;
	QString status_ = "BATC wideband spectrum - off";
	std::vector<qo100::Slot> slots_;
	double tx_down_ = NAN, dbb_ = NAN, beacon_ = NAN, txlevel_ = NAN;
	int tx_sr_ = 0;
	bool on_air_ = false;
	QPointF mouse_{-1, -1};
};

} // namespace datvtx
