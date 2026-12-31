// DATV-TX for OBS - the control dock
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "config.hpp"

#include <obs.h>

#include <QWidget>

#include <limits>

class QComboBox;
class QLineEdit;
class QSpinBox;
class QDoubleSpinBox;
class QCheckBox;
class QPushButton;
class QSlider;
class QLabel;
class QPlainTextEdit;
class QTimer;
class QFormLayout;

namespace datvtx {
class Spectrum;
}

namespace datvtx {

class Dock : public QWidget {
	Q_OBJECT
public:
	explicit Dock(QWidget *parent = nullptr);
	~Dock() override;
	void save_settings();

	// remote control (obs-websocket vendor requests): run on the UI thread; out gets the response
	void remote_status(obs_data_t *out);
	void remote_get_settings(obs_data_t *out);
	void remote_set_settings(obs_data_t *in, obs_data_t *out);
	void remote_start(obs_data_t *in, obs_data_t *out);
	void remote_stop(obs_data_t *out);
	void remote_ptt(obs_data_t *in, obs_data_t *out);
	void remote_level(obs_data_t *in, obs_data_t *out);
	void remote_encoders(obs_data_t *out);
	void remote_optimise(obs_data_t *out);
	static Dock *instance();

private slots:
	void on_start();
	void on_ptt();
	void on_tick();
	void refresh_state();
	void on_channel(double downlink_mhz, int sr);
	void on_level(double dbb);

private:
	void build();
	void load_settings();
	void to_form();
	void from_form();
	void refill_fec();
	void update_rates();
	void add_log(const QString &s);
	void push_guide();
	void radio_rows();
	void apply_optimise(bool asked);
	void level_tick();
	double level_target() const;

	Config cfg_;
	QComboBox *radio_, *standard_, *constel_, *sr_, *fec_, *frames_, *rolloff_, *encoder_, *size_, *fps_;
	QLineEdit *call_, *host_, *provider_, *device_;
	QCheckBox *amp_, *cal_, *sound_, *auto_opt_;
	QPushButton *optimise_;
	int last_opt_sr_ = 0;
	QLabel *radio_help_;
	QFormLayout *radio_form_;
	QDoubleSpinBox *freq_, *gain_, *limit_;
	QSpinBox *audio_, *keyint_, *lips_, *port_;
	QCheckBox *pilots_;
	QPushButton *start_, *ptt_;
	QSlider *gain_slider_;
	QLabel *rates_, *status_;
	QPlainTextEdit *log_, *guide_text_;
	QLineEdit *guide_title_, *targets_;
	QCheckBox *spec_on_, *backoff_;
	QPushButton *level_;
	Spectrum *spectrum_;
	QLabel *pcr_;
	double dbb_ = std::numeric_limits<double>::quiet_NaN();
	qint64 level_next_ms_ = 0, over_since_ms_ = 0, last_backoff_ms_ = 0;
	bool level_said_ = false;
	unsigned long long drop_events_seen_ = 0;
	QTimer *timer_;
	bool loading_ = false;
};

} // namespace datvtx
