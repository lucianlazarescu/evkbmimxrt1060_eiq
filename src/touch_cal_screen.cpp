/*
 * Five-point touch calibration screen: four corners and the centre.
 *
 * The raw taps are captured by the touch thread and handed over through a
 * message queue, so all LVGL calls stay on the thread that runs
 * lv_timer_handler(). TouchCalScreen::process() must be called from it.
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <lvgl.h>

#include "app_settings.h"
#include "fota_ui.h"
#include "resistive_touch.h"
#include "touch_cal_screen.h"

LOG_MODULE_REGISTER(touch_cal_ui, LOG_LEVEL_INF);

namespace {

TouchCalScreen touchCalScreen;

struct CalCaptureEvent {
	int16_t rawX;
	int16_t rawY;
};

K_MSGQ_DEFINE(calCaptureEvents, sizeof(CalCaptureEvent), 2, 4);

} /* namespace */

TouchCalScreen &TouchCalScreen::instance(void)
{
	return touchCalScreen;
}

void TouchCalScreen::onCaptured(int16_t rawX, int16_t rawY, void *userData)
{
	ARG_UNUSED(userData);

	CalCaptureEvent event = {
		rawX,
		rawY,
	};

	/* Runs in the touch thread: only queue the event */
	if (k_msgq_put(&calCaptureEvents, &event, K_NO_WAIT) < 0) {
		LOG_ERR("Cannot queue calibration point");
	}
}

void TouchCalScreen::updateNetLabel(void)
{
	bool up = FotaUi::instance().networkUp();

	if (netLabel_ == NULL || up == netUpShown_) {
		return;
	}

	netUpShown_ = up;
	lv_label_set_text(netLabel_, up ? "NET OK" : "NO NET");
}

void TouchCalScreen::showStep(const char *note)
{
	int x;
	int y;

	switch (step_) {
	case 0:
		x = kInset;
		y = kInset;
		break;
	case 1:
		x = ResistiveTouch::ScreenW - 1 - kInset;
		y = kInset;
		break;
	case 2:
		x = ResistiveTouch::ScreenW - 1 - kInset;
		y = ResistiveTouch::ScreenH - 1 - kInset;
		break;
	case 3:
		x = kInset;
		y = ResistiveTouch::ScreenH - 1 - kInset;
		break;
	default:
		x = ResistiveTouch::ScreenW / 2;
		y = ResistiveTouch::ScreenH / 2;
		break;
	}

	points_[step_].scr_x = (int16_t)x;
	points_[step_].scr_y = (int16_t)y;

	lv_obj_set_pos(ring_, x - kRingSize / 2, y - kRingSize / 2);
	lv_obj_set_pos(dot_, x - kDotSize / 2, y - kDotSize / 2);
	lv_label_set_text_fmt(label_, "%sPress the crosshair firmly\n%d/%d", note, step_ + 1,
			      kPoints);
}

void TouchCalScreen::arm(void)
{
	deadlineMs_ = k_uptime_get() + kTimeoutMs;
	ResistiveTouch::capture(onCaptured, NULL);
}

void TouchCalScreen::finish(void)
{
	active_ = false;
	LOG_INF("Calibration screen closed");

	/* Last argument deletes the calibration screen and its children */
	lv_screen_load_anim(returnScreen_, LV_SCREEN_LOAD_ANIM_NONE, 0, 0, true);
	screen_ = NULL;
	ring_ = NULL;
	dot_ = NULL;
	label_ = NULL;
	netLabel_ = NULL;
}

void TouchCalScreen::handleCapture(int16_t rawX, int16_t rawY)
{
	int err = 0;
	int ret;

	points_[step_].raw_x = rawX;
	points_[step_].raw_y = rawY;
	LOG_INF("Cal point %d: raw=(%d, %d) -> screen=(%d, %d)", step_ + 1, rawX, rawY,
		points_[step_].scr_x, points_[step_].scr_y);

	if (++step_ < kPoints) {
		showStep("");
		arm();
		return;
	}

	ret = ResistiveTouch::calibrate(points_, kPoints, &err);
	if (ret == 0) {
		AppSettings::instance().setCalibrationDone(true);
		finish();
		return;
	}

	LOG_WRN("Calibration rejected (%d), max error %d px, retrying", ret, err);
	step_ = 0;
	showStep("Calibration failed, try again\n");
	arm();
}

void TouchCalScreen::process(void)
{
	CalCaptureEvent event;

	updateNetLabel();

	while (k_msgq_get(&calCaptureEvents, &event, K_NO_WAIT) == 0) {
		if (active_) {
			handleCapture(event.rawX, event.rawY);
		}
	}

	if (active_ && k_uptime_get() > deadlineMs_) {
		LOG_WRN("Calibration timed out, keeping the current calibration");
		ResistiveTouch::captureCancel();
		finish();
	}
}

void TouchCalScreen::start(void)
{
	if (active_) {
		LOG_WRN("Calibration screen is already open");
		return;
	}

	returnScreen_ = lv_screen_active();
	step_ = 0;

	screen_ = lv_obj_create(NULL);
	lv_obj_set_style_pad_all(screen_, 0, 0);

	/* Top-centre keeps the indicator clear of the corner calibration targets */
	netLabel_ = lv_label_create(screen_);
	lv_obj_align(netLabel_, LV_ALIGN_TOP_MID, 0, 4);
	netUpShown_ = FotaUi::instance().networkUp();
	lv_label_set_text(netLabel_, netUpShown_ ? "NET OK" : "NO NET");

	label_ = lv_label_create(screen_);
	lv_label_set_long_mode(label_, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(label_, 320);
	lv_obj_set_style_text_align(label_, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_align(label_, LV_ALIGN_CENTER, 0, -50);

	ring_ = lv_obj_create(screen_);
	lv_obj_set_size(ring_, kRingSize, kRingSize);
	lv_obj_set_style_pad_all(ring_, 0, 0);
	lv_obj_set_style_radius(ring_, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_bg_opa(ring_, LV_OPA_TRANSP, 0);
	lv_obj_set_style_border_width(ring_, 2, 0);
	lv_obj_set_style_border_color(ring_, lv_color_make(255, 0, 0), 0);

	dot_ = lv_obj_create(screen_);
	lv_obj_set_size(dot_, kDotSize, kDotSize);
	lv_obj_set_style_pad_all(dot_, 0, 0);
	lv_obj_set_style_radius(dot_, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_border_width(dot_, 0, 0);
	lv_obj_set_style_bg_color(dot_, lv_color_make(255, 0, 0), 0);

	showStep("");
	lv_screen_load(screen_);

	active_ = true;
	arm();
	LOG_INF("Calibration screen opened");
}
