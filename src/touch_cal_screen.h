#ifndef TOUCH_CAL_SCREEN_H_
#define TOUCH_CAL_SCREEN_H_

#include <stdint.h>

#include <lvgl.h>

#include "resistive_touch.h"

/*
 * Five-point touch calibration screen: four corners and the centre.
 * All LVGL work is done from TouchCalScreen::process(), which must be called
 * from the thread that runs lv_timer_handler().
 */
class TouchCalScreen {
public:
	static TouchCalScreen &instance();

	/** Open the calibration screen over the current screen. */
	void start();

	/** Consume captured taps and timeout. Call from the LVGL thread. */
	void process();

	/** Internal: called by the touch thread through ResistiveTouch::capture(). */
	static void onCaptured(int16_t rawX, int16_t rawY, void *userData);

private:
	static constexpr int kPoints = 5;
	static constexpr int kInset = 32;
	static constexpr int kTimeoutMs = 120000;
	static constexpr int kRingSize = 28;
	static constexpr int kDotSize = 6;

	lv_obj_t *screen_;
	lv_obj_t *ring_;
	lv_obj_t *dot_;
	lv_obj_t *label_;
	lv_obj_t *netLabel_;
	lv_obj_t *returnScreen_;
	ResistiveTouch::CalPoint points_[kPoints];
	int step_;
	int64_t deadlineMs_;
	bool active_;
	bool netUpShown_;

	void updateNetLabel();
	void showStep(const char *note);
	void arm();
	void finish();
	void handleCapture(int16_t rawX, int16_t rawY);
};

#endif /* TOUCH_CAL_SCREEN_H_ */
