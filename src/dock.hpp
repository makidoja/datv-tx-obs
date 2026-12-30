// DATV-TX for OBS - the control dock
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "config.hpp"

#include <QWidget>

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

namespace datvtx {

class Dock : public QWidget {
	Q_OBJECT
public:
	explicit Dock(QWidget *parent = nullptr);
	~Dock() override;
	void save_settings();

private slots:
	void on_start();
	void on_ptt();
	void on_tick();
	void refresh_state();

private:
	void build();
	void load_settings();
	void to_form();
	void from_form();
	void refill_fec();
	void update_rates();
	void add_log(const QString &s);

	Config cfg_;
	QComboBox *radio_, *standard_, *constel_, *sr_, *fec_, *frames_, *rolloff_, *encoder_, *size_, *fps_;
	QLineEdit *call_, *host_, *provider_;
	QDoubleSpinBox *freq_, *gain_, *limit_;
	QSpinBox *audio_, *keyint_, *lips_;
	QCheckBox *pilots_;
	QPushButton *start_, *ptt_;
	QSlider *gain_slider_;
	QLabel *rates_, *status_;
	QPlainTextEdit *log_;
	QTimer *timer_;
	bool loading_ = false;
};

} // namespace datvtx
