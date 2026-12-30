// DATV-TX for OBS - QO-100 wideband spectrum (the BATC live FFT, as m0dts' QO-100 WB Live Tune and OpenTuner)
// SPDX-License-Identifier: GPL-3.0-or-later
#include "spectrum.hpp"

#include <QDateTime>
#include <QFontMetrics>
#include <QLinearGradient>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>

#include <cmath>

namespace datvtx {

using namespace qo100;

static constexpr int kRows = 5, kTopRow = 3, kRowH = 9;
static const QColor kAmber(255, 176, 32), kGreen(60, 200, 110), kRed(255, 80, 80), kAccent(80, 160, 255);

Spectrum::Spectrum(QWidget *parent) : QWidget(parent), slots_(channel_slots())
{
	setMouseTracking(true);
	setCursor(Qt::PointingHandCursor);
	setMinimumHeight(130);
}

Spectrum::~Spectrum()
{
	feed_.stop();
}

void Spectrum::set_feed(bool on)
{
	if (on == feed_.running())
		return;
	if (!on) {
		feed_.stop();
		status_ = "BATC wideband spectrum - off";
		fft_.clear();
		dbb_ = NAN;
		emit level_updated(dbb_);
		update();
		return;
	}
	status_ = "BATC wideband spectrum - connecting...";
	QPointer<Spectrum> self(this);
	feed_.start(
		[this, self](std::vector<uint16_t> &&d) {
			{
				std::lock_guard<std::mutex> l(m_);
				pending_ = std::move(d);
				if (have_pending_)
					return;   // the UI hasn't taken the last one yet
				have_pending_ = true;
			}
			QMetaObject::invokeMethod(this, "frame_arrived", Qt::QueuedConnection);
		},
		[this, self](const std::string &s) {
			QString q = QString::fromStdString(s);
			QMetaObject::invokeMethod(
				this,
				[self, q] {
					if (self) {
						self->status_ = q;
						self->update();
					}
				},
				Qt::QueuedConnection);
		});
	update();
}

void Spectrum::frame_arrived()
{
	{
		std::lock_guard<std::mutex> l(m_);
		fft_.swap(pending_);
		have_pending_ = false;
	}
	last_frame_ms_ = QDateTime::currentMSecsSinceEpoch();
	auto lv = measure(fft_, tx_down_, tx_sr_);
	beacon_ = lv.beacon;
	txlevel_ = lv.tx;
	// light smoothing so the readout is steady while adjusting power
	if (std::isnan(lv.dbb))
		dbb_ = NAN;
	else
		dbb_ = std::isnan(dbb_) ? lv.dbb : dbb_ * 0.6 + lv.dbb * 0.4;
	emit level_updated(dbb_);
	update();
}

void Spectrum::set_transmit(double uplink, int sr, bool on_air)
{
	double down = uplink + kUplinkOffsetMHz;
	if (std::fabs(down - tx_down_) > 1e-6 || sr != tx_sr_)
		dbb_ = NAN;
	tx_down_ = down;
	tx_sr_ = sr;
	on_air_ = on_air;
	update();
}

// ------------------------------------------------------------------ geometry

QRectF Spectrum::plot() const
{
	double h = height() - 12 - kRows * (kRowH + 2) - 14;
	return QRectF(6, 4, std::max(20, width() - 12), std::max(30.0, h));
}

QRectF Spectrum::row_rect(int row) const
{
	QRectF p = plot();
	double top = p.bottom() + 4 + (kTopRow - row) * (kRowH + 2);
	return QRectF(p.left(), top, p.width(), kRowH);
}

double Spectrum::x_of(double mhz) const
{
	QRectF p = plot();
	return p.left() + (mhz - kStartMHz) / kSpanMHz * p.width();
}

double Spectrum::mhz_of(double x) const
{
	QRectF p = plot();
	return kStartMHz + (x - p.left()) / p.width() * kSpanMHz;
}

QRectF Spectrum::slot_rect(const Slot &s) const
{
	QRectF row = row_rect(s.row);
	if (s.row == -1) {
		double a = x_of(s.centre - 0.06), b = x_of(s.centre + 0.06);
		return QRectF(a, row.top(), std::max(2.0, b - a), row.height());
	}
	double bw = s.sr / 1000.0 * 1.2;
	double pitch = s.row == 0 ? 0.25 : (s.row == 1 || s.row == 2) ? 0.5 : bw;
	double w = std::min(bw, pitch) - 0.04;
	double x0 = x_of(s.centre - w / 2), x1 = x_of(s.centre + w / 2);
	return QRectF(x0, row.top(), std::max(2.0, x1 - x0), row.height());
}

const Slot *Spectrum::slot_at(QPointF pt) const
{
	for (auto &s : slots_)
		if (slot_rect(s).contains(pt))
			return &s;
	return nullptr;
}

double Spectrum::level_y(double level) const
{
	QRectF p = plot();
	double n = std::max(0.0, std::min(1.0, level / 65535.0 * 1.55));
	return p.bottom() - n * p.height();
}

// ------------------------------------------------------------------ mouse

void Spectrum::mouseMoveEvent(QMouseEvent *e)
{
	mouse_ = e->position();
	update();
}

void Spectrum::leaveEvent(QEvent *)
{
	mouse_ = QPointF(-1, -1);
	update();
}

void Spectrum::mousePressEvent(QMouseEvent *e)
{
	if (e->button() != Qt::LeftButton)
		return;
	const Slot *s = slot_at(e->position());
	if (s) {
		if (s->centre < 10492)
			return;   // the beacon isn't a transmit channel
		// narrow in-between row: keep a symbol rate of 66 KS or less, otherwise take 66
		emit channel_picked(s->centre, s->row == -1 && tx_sr_ > 0 && tx_sr_ <= 66 ? 0 : s->sr);
		return;
	}
	if (!plot().contains(e->position()))
		return;
	double f = std::round((mhz_of(e->position().x()) - 10492.75) / 0.25) * 0.25 + 10492.75;
	if (f < 10492.75 || f > 10499.25)
		return;
	emit channel_picked(f, 0);
}

// ------------------------------------------------------------------ paint

static QColor level_colour(double dbb)
{
	auto st = level_state(dbb);
	return st == LevelState::Over ? kRed : st == LevelState::Warn ? kAmber : kGreen;
}

void Spectrum::paintEvent(QPaintEvent *)
{
	QPainter g(this);
	g.setRenderHint(QPainter::Antialiasing);
	g.fillRect(rect(), QColor(13, 20, 30));
	QRectF p = plot();
	g.fillRect(p, QColor(4, 10, 18));
	QFont small = font();
	small.setPointSizeF(7);
	QFont mid = font();
	mid.setPointSizeF(8);
	mid.setBold(true);

	// grid every 1 MHz
	g.setFont(small);
	g.setPen(QPen(QColor(142, 165, 190, 40), 1, Qt::DotLine));
	for (int m = 10491; m <= 10499; m++) {
		double x = x_of(m);
		g.drawLine(QPointF(x, p.top()), QPointF(x, p.bottom()));
	}
	g.setPen(QColor(140, 155, 175));
	for (int m = 10491; m <= 10499; m++)
		g.drawText(QRectF(x_of(m) - 30, height() - 13, 60, 12), Qt::AlignCenter, QString::number(m));

	bool fresh = !fft_.empty() && QDateTime::currentMSecsSinceEpoch() - last_frame_ms_ < 10000;
	if (fresh) {
		QPainterPath path;
		path.moveTo(p.left(), p.bottom());
		size_t n = fft_.size();
		for (size_t i = 0; i < n; i++) {
			double x = p.left() + (double)i / std::max<size_t>(1, n - 1) * p.width();
			path.lineTo(x, level_y(fft_[i]));
		}
		path.lineTo(p.right(), p.bottom());
		path.closeSubpath();
		QLinearGradient grad(0, p.top(), 0, p.bottom());
		grad.setColorAt(0, QColor(170, 40, 160, 200));
		grad.setColorAt(1, QColor(30, 40, 230, 200));
		g.fillPath(path, grad);
	} else {
		g.setFont(mid);
		g.setPen(QColor(140, 155, 175));
		g.drawText(p.adjusted(8, 6, -8, -6), Qt::AlignLeft | Qt::AlignTop,
			   status_.isEmpty() ? QString("BATC wideband spectrum - waiting for data...") : status_);
	}

	// band plan strip along the bottom of the plot
	{
		double h = 13, top = p.bottom() - h;
		g.setFont(small);
		const auto &segs = band_plan();
		for (size_t i = 0; i < segs.size(); i++) {
			auto &s = segs[i];
			double x0 = std::max(p.left(), x_of(s.start)), x1 = std::min(p.right(), x_of(s.end));
			if (x1 - x0 < 4)
				continue;
			QColor c(s.r, s.g, s.b);
			QColor fill = c;
			fill.setAlpha(55);
			g.fillRect(QRectF(x0 + 1, top, x1 - x0 - 2, h), fill);
			QColor line = c;
			line.setAlpha(200);
			g.setPen(QPen(line, 2));
			g.drawLine(QPointF(x0 + 1, top), QPointF(x1 - 1, top));
			if (i > 0) {
				g.setPen(QPen(QColor(142, 165, 190, 110), 1, Qt::DashLine));
				g.drawLine(QPointF(x0, p.top()), QPointF(x0, p.bottom()));
			}
			QRectF box(x0 + 2, top, x1 - x0 - 4, h);
			QString text = s.name;
			if (QFontMetrics(small).horizontalAdvance(text) > box.width())
				text = s.short_name;
			g.setPen(QColor(242, 247, 252, 235));
			g.drawText(box, Qt::AlignCenter, QFontMetrics(small).elidedText(text, Qt::ElideRight, (int)box.width()));
		}
	}

	// beacon reference and the transmit level
	if (fresh && !std::isnan(beacon_)) {
		double yb = level_y(beacon_);
		g.setPen(QPen(QColor(255, 255, 255, 200), 1, Qt::DashLine));
		g.drawLine(QPointF(p.left(), yb), QPointF(p.right(), yb));
		g.setFont(small);
		g.drawText(QPointF(x_of(10492.3), yb - 3), "beacon 0 dBb");
	}
	if (fresh && !std::isnan(dbb_)) {
		QColor lc = level_colour(dbb_);
		QString txt = QString("%1%2%3 dBb").arg(on_air_ ? "TX  " : "channel  ").arg(dbb_ >= 0 ? "+" : "").arg(dbb_, 0, 'f', 1);
		QFont big = font();
		big.setPointSizeF(11);
		big.setBold(true);
		g.setFont(big);
		QFontMetrics fm(big);
		QRectF box(p.right() - fm.horizontalAdvance(txt) - 14, p.top() + 3, fm.horizontalAdvance(txt) + 10, fm.height() + 2);
		g.fillRect(box, QColor(13, 28, 45, 200));
		g.setPen(lc);
		g.drawText(box, Qt::AlignCenter, txt);
		if (!std::isnan(txlevel_)) {
			double y = level_y(txlevel_), bw = std::max(0.03, tx_sr_ / 1000.0 * 1.2);
			g.setPen(QPen(lc, 1.5));
			g.drawLine(QPointF(x_of(tx_down_ - bw / 2), y), QPointF(x_of(tx_down_ + bw / 2), y));
		}
	}

	// transmit marker
	if (!std::isnan(tx_down_) && tx_down_ > kStartMHz && tx_down_ < kStartMHz + kSpanMHz) {
		double bw = std::max(0.03, tx_sr_ / 1000.0 * 1.2);
		double x0 = x_of(tx_down_ - bw / 2), x1 = x_of(tx_down_ + bw / 2);
		QColor c = on_air_ ? QColor(255, 70, 70) : kAmber;
		QColor f = c;
		f.setAlpha(50);
		g.fillRect(QRectF(x0, p.top(), std::max(2.0, x1 - x0), p.height()), f);
		g.setPen(QPen(c, 1.5));
		g.drawLine(QPointF(x_of(tx_down_), p.top()), QPointF(x_of(tx_down_), p.bottom()));
		g.setFont(mid);
		QString lbl = QString("%1%2").arg(on_air_ ? "TX " : "").arg(tx_down_, 0, 'f', 2);
		int w = QFontMetrics(mid).horizontalAdvance(lbl);
		double lx = x1 + 3;
		if (lx + w > p.right())
			lx = x0 - w - 3;
		g.drawText(QPointF(lx, p.bottom() - 18), lbl);
	}

	// channel rows
	const Slot *hover = slot_at(mouse_);
	for (auto &s : slots_) {
		QRectF r = slot_rect(s);
		bool is_tx = !std::isnan(tx_down_) && std::fabs(s.centre - tx_down_) < 0.01 && s.sr == tx_sr_;
		bool is_hover = hover && hover->centre == s.centre && hover->row == s.row;
		QColor fill = s.centre < 10492 ? QColor(70, 90, 110)
			      : is_tx         ? (on_air_ ? QColor(214, 48, 49) : kAmber)
			      : is_hover      ? kAccent
					      : QColor(95, 105, 170);
		if (s.row == -1) {
			bool mine = !std::isnan(tx_down_) && std::fabs(s.centre - tx_down_) < 0.01 && tx_sr_ <= 66;
			fill = mine ? (on_air_ ? QColor(Qt::white) : kAmber) : is_hover ? QColor(255, 130, 130) : QColor(214, 48, 49);
		}
		g.fillRect(r, fill);
	}

	// hover readout
	if (mouse_.x() >= 0) {
		QString text;
		if (hover && hover->row == -1)
			text = QString("CH %1   %2 ↓  %3 ↑  up to 66 KS")
				       .arg((int)std::lround((hover->centre - 10492.50) / 0.25))
				       .arg(hover->centre, 0, 'f', 2)
				       .arg(hover->centre - kUplinkOffsetMHz, 0, 'f', 2);
		else if (hover && hover->centre >= 10492)
			text = QString("%1 ↓  %2 ↑  %3 KS").arg(hover->centre, 0, 'f', 2).arg(hover->centre - kUplinkOffsetMHz, 0, 'f', 2).arg(hover->sr);
		else if (p.contains(mouse_)) {
			double f = std::round((mhz_of(mouse_.x()) - 10492.75) / 0.25) * 0.25 + 10492.75;
			if (f >= 10492.75 && f <= 10499.25)
				text = QString("%1 ↓  %2 ↑").arg(f, 0, 'f', 2).arg(f - kUplinkOffsetMHz, 0, 'f', 2);
		}
		if (!text.isEmpty()) {
			g.setFont(mid);
			QFontMetrics fm(mid);
			double w = fm.horizontalAdvance(text) + 8;
			double x = std::min(std::max(p.left(), mouse_.x() + 12), p.right() - w - 4);
			QRectF box(x, p.top() + 3, w, fm.height() + 4);
			g.fillRect(box, QColor(13, 28, 45, 220));
			g.setPen(QColor(230, 236, 242));
			g.drawText(box, Qt::AlignCenter, text);
		}
	}
}

} // namespace datvtx
