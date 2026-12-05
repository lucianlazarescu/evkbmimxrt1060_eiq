#ifndef APP_SETTINGS_H_
#define APP_SETTINGS_H_

#include <stdint.h>

/*
 * Small persistent application settings backed by Zephyr settings/NVS.
 * Stores the touch-calibration flag and the camera adjustments made from
 * the Camera screen settings panel.
 */

enum class CameraAdjustment : uint8_t {
	Brightness,
	Contrast,
	Saturation,
	Sharpness,
	Zoom,
};

struct CameraAdjustments {
	/* Driver defaults from Zephyr's OV7725 register table, plus LVGL scale. */
	uint8_t brightness = 0x08;
	uint8_t contrast = 0x20;
	uint8_t saturation = 0x65;
	uint8_t sharpness = 0x08;
	uint8_t zoom = 145;
};

enum class AudioAdjustment : uint8_t {
	MicGain,
	HeadphoneGain,
	SpeakerGain,
};

struct AudioAdjustments {
	uint8_t micGain = 0x17;       // WM8960 R20/R21 (0-63, default ~23)
	uint8_t headphoneGain = 0x79; // WM8960 R2/R3  (0-127, default ~121)
	uint8_t speakerGain = 0x79;   // WM8960 R22/R23 (0-127, default ~121)
};

class AppSettings {
public:
	static AppSettings &instance();

	/** Initialise the settings backend and load stored values. */
	void init();

	bool calibrationDone() const;

	/** Persist the calibration flag by default; the settings loader passes false. */
	void setCalibrationDone(bool done, bool persist = true);

	CameraAdjustments cameraAdjustments() const { return cameraAdjustments_; }

	void setCameraAdjustment(CameraAdjustment adjustment, uint8_t value, bool persist = true);
	void setCameraAdjustments(const CameraAdjustments &adjustments, bool persist = true);

	static CameraAdjustments defaultCameraAdjustments() { return CameraAdjustments{}; }
	static uint8_t cameraMin(CameraAdjustment adjustment);
	static uint8_t cameraMax(CameraAdjustment adjustment);

	AudioAdjustments audioAdjustments() const { return audioAdjustments_; }

	void setAudioAdjustment(AudioAdjustment adjustment, uint8_t value, bool persist = true);
	void setAudioAdjustments(const AudioAdjustments &adjustments, bool persist = true);

	static AudioAdjustments defaultAudioAdjustments() { return AudioAdjustments{}; }
	static uint8_t audioMin(AudioAdjustment adjustment);
	static uint8_t audioMax(AudioAdjustment adjustment);

	static constexpr uint8_t kMinBacklightPercent = 10U;  /* slider floor, never black */
	static constexpr unsigned int kMinBacklightDuty = 15U; /* PWM duty at the slider floor, tune after testing */
	static constexpr unsigned int kMaxBacklightPwmDuty = 90U; /* highest PWM duty before the driver dips, tune */
	uint8_t lcdBacklight() const { return lcdBacklight_; }
	static uint8_t defaultLcdBacklight() { return 20U; }

	/** Update cached/persisted backlight percentage (0..100). */
	void setLcdBacklight(uint8_t percent, bool persist = true);

	/** Drive PWM duty cycle (0..100%) on the LCD backlight node. */
	void setBacklightPercent(unsigned int percent);

private:
	bool calibrationDone_ = false;
	CameraAdjustments cameraAdjustments_{};
	AudioAdjustments audioAdjustments_{};
	uint8_t lcdBacklight_ = 20U;
};

#endif /* APP_SETTINGS_H_ */
