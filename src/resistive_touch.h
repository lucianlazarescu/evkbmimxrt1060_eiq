#ifndef RESISTIVE_TOUCH_H_
#define RESISTIVE_TOUCH_H_

#include <stddef.h>
#include <stdint.h>

/*
 * Direct 4-wire resistive touch driver feeding the Zephyr input subsystem.
 * The polling thread and the hardware access are private to resistive_touch.cpp.
 */
class ResistiveTouch {
public:
	/* Size of the LCD the touch panel is mounted on, in pixels. */
	static constexpr int ScreenW = 480;
	static constexpr int ScreenH = 272;

	/** One calibration pair: raw ADC reading and the screen pixel that was tapped. */
	struct CalPoint {
		int16_t raw_x;
		int16_t raw_y;
		int16_t scr_x;
		int16_t scr_y;
	};

	/** Called from the touch thread with the averaged raw reading of a captured tap. */
	using CaptureCb = void (*)(int16_t raw_x, int16_t raw_y, void *userData);

	/**
	 * Capture the next tap as a raw, averaged ADC reading.
	 * While a capture is pending no events reach LVGL.
	 */
	static void capture(CaptureCb cb, void *userData);

	/** Abort a pending capture. */
	static void captureCancel();

	/**
	 * Least-squares affine fit from raw readings to screen pixels.
	 * Needs at least 3 points; 5 or more recommended.
	 */
	static int calibrate(const CalPoint *pts, size_t n, int *maxErrPx);
};

#endif /* RESISTIVE_TOUCH_H_ */
