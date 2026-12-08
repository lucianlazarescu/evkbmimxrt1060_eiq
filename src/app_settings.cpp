/*
 * Persistent application settings.
 *
 * The Zephyr settings subsystem uses the NVS backend in resume.conf as well,
 * so sharing it here does not conflict with the FOTA resume offset.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/util.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/pwm.h>

#if defined(CONFIG_BOARD_NATIVE_SIM) && defined(CONFIG_FLASH_SIMULATOR)
#include "flash_sim.h"
#endif

#include "app_settings.h"

LOG_MODULE_REGISTER(app_settings, LOG_LEVEL_INF);

namespace {

AppSettings appSettings;

const char *const kCalDoneKey = "app/cal_done";
const char *const kCameraAdjustKey = "camera/adjust";
const char *const kLcdBacklightKey = "lcd/backlight";

void clampCameraAdjustments(CameraAdjustments &adjustments)
{
	adjustments.brightness = MIN(adjustments.brightness,
				     AppSettings::cameraMax(CameraAdjustment::Brightness));
	adjustments.contrast = MIN(adjustments.contrast,
				   AppSettings::cameraMax(CameraAdjustment::Contrast));
	adjustments.saturation = MIN(adjustments.saturation,
				     AppSettings::cameraMax(CameraAdjustment::Saturation));
	adjustments.sharpness = MIN(adjustments.sharpness,
				    AppSettings::cameraMax(CameraAdjustment::Sharpness));
	adjustments.zoom = CLAMP(adjustments.zoom,
				 AppSettings::cameraMin(CameraAdjustment::Zoom),
				 AppSettings::cameraMax(CameraAdjustment::Zoom));
}

#if DT_NODE_HAS_PROP(DT_NODELABEL(lcd_backlight), pwms) && \
	DT_NODE_HAS_STATUS_OKAY(DT_PWMS_CTLR(DT_NODELABEL(lcd_backlight)))
#define APP_SETTINGS_HAS_LCD_BACKLIGHT 1
static const struct pwm_dt_spec kBacklight = PWM_DT_SPEC_GET(DT_NODELABEL(lcd_backlight));
#else
#define APP_SETTINGS_HAS_LCD_BACKLIGHT 0
#endif

} /* namespace */

AppSettings &AppSettings::instance(void)
{
	return appSettings;
}

void AppSettings::init(void)
{
#if defined(CONFIG_BOARD_NATIVE_SIM) && defined(CONFIG_FLASH_SIMULATOR)
	load_sim_flash_at_boot();
#endif	
	int rc = settings_subsys_init();

	if (rc != 0) {
		LOG_ERR("Settings subsystem init failed (%d)", rc);
		return;
	}

	rc = settings_load();
	if (rc != 0) {
		LOG_ERR("Settings load failed (%d), using defaults", rc);
	}
}

bool AppSettings::calibrationDone(void) const
{
	return calibrationDone_;
}

void AppSettings::setCalibrationDone(bool done, bool persist)
{
	calibrationDone_ = done;

	if (!persist) {
		return;
	}

	int rc = settings_save_one(kCalDoneKey, done ? "1" : "0", 1);
	if (rc != 0) {
		LOG_ERR("Cannot save calibration state (%d)", rc);
	} else {
		LOG_INF("Calibration state saved: %s", done ? "done" : "needed");
	}
}

uint8_t AppSettings::cameraMin(CameraAdjustment adjustment)
{
	switch (adjustment) {
	case CameraAdjustment::Zoom:
		return 128;
	case CameraAdjustment::Brightness:
	case CameraAdjustment::Contrast:
	case CameraAdjustment::Saturation:
	case CameraAdjustment::Sharpness:
	default:
		return 0;
	}
}

uint8_t AppSettings::cameraMax(CameraAdjustment adjustment)
{
	switch (adjustment) {
	case CameraAdjustment::Brightness:
		return 0x80;
	case CameraAdjustment::Contrast:
		return 0x80;
	case CameraAdjustment::Saturation:
		return 0xff;
	case CameraAdjustment::Sharpness:
		return 0x0f;
	case CameraAdjustment::Zoom:
		return 255;
	default:
		return 0;
	}
}

void AppSettings::setCameraAdjustment(CameraAdjustment adjustment, uint8_t value, bool persist)
{
	uint8_t min = cameraMin(adjustment);
	uint8_t max = cameraMax(adjustment);

	if (value < min) {
		value = min;
	} else if (value > max) {
		value = max;
	}

	switch (adjustment) {
	case CameraAdjustment::Brightness:
		cameraAdjustments_.brightness = value;
		break;
	case CameraAdjustment::Contrast:
		cameraAdjustments_.contrast = value;
		break;
	case CameraAdjustment::Saturation:
		cameraAdjustments_.saturation = value;
		break;
	case CameraAdjustment::Sharpness:
		cameraAdjustments_.sharpness = value;
		break;
	case CameraAdjustment::Zoom:
		cameraAdjustments_.zoom = value;
		break;
	}

	if (persist) {
		setCameraAdjustments(cameraAdjustments_, true);
	}
}

void AppSettings::setCameraAdjustments(const CameraAdjustments &adjustments, bool persist)
{
	cameraAdjustments_ = adjustments;
	clampCameraAdjustments(cameraAdjustments_);

	if (!persist) {
		return;
	}

	int rc = settings_save_one(kCameraAdjustKey, &cameraAdjustments_,
				   sizeof(cameraAdjustments_));
	if (rc != 0) {
		LOG_ERR("Cannot save camera adjustments (%d)", rc);
	} else {
		LOG_INF("Camera adjustments saved");
	}
}

namespace {

const char *const kAudioAdjustKey = "audio/adjust";

void clampAudioAdjustments(AudioAdjustments &adjustments)
{
	adjustments.micGain = MIN(adjustments.micGain,
				    AppSettings::audioMax(AudioAdjustment::MicGain));
	adjustments.headphoneGain = MIN(adjustments.headphoneGain,
					AppSettings::audioMax(AudioAdjustment::HeadphoneGain));
	adjustments.speakerGain = MIN(adjustments.speakerGain,
				      AppSettings::audioMax(AudioAdjustment::SpeakerGain));
}

} /* namespace */

uint8_t AppSettings::audioMin(AudioAdjustment adjustment)
{
	switch (adjustment) {
	case AudioAdjustment::MicGain:
	case AudioAdjustment::HeadphoneGain:
	case AudioAdjustment::SpeakerGain:
	default:
		return 0;
	}
}

uint8_t AppSettings::audioMax(AudioAdjustment adjustment)
{
	switch (adjustment) {
	case AudioAdjustment::MicGain:
		return 63;
	case AudioAdjustment::HeadphoneGain:
	case AudioAdjustment::SpeakerGain:
		return 127;
	default:
		return 0;
	}
}

void AppSettings::setAudioAdjustment(AudioAdjustment adjustment, uint8_t value, bool persist)
{
	uint8_t min = audioMin(adjustment);
	uint8_t max = audioMax(adjustment);

	if (value < min) {
		value = min;
	} else if (value > max) {
		value = max;
	}

	switch (adjustment) {
	case AudioAdjustment::MicGain:
		audioAdjustments_.micGain = value;
		break;
	case AudioAdjustment::HeadphoneGain:
		audioAdjustments_.headphoneGain = value;
		break;
	case AudioAdjustment::SpeakerGain:
		audioAdjustments_.speakerGain = value;
		break;
	}

	if (persist) {
		setAudioAdjustments(audioAdjustments_, true);
	}
}

void AppSettings::setAudioAdjustments(const AudioAdjustments &adjustments, bool persist)
{
	audioAdjustments_ = adjustments;
	clampAudioAdjustments(audioAdjustments_);

	if (!persist) {
		return;
	}

	int rc = settings_save_one(kAudioAdjustKey, &audioAdjustments_,
				   sizeof(audioAdjustments_));
	if (rc != 0) {
		LOG_ERR("Cannot save audio adjustments (%d)", rc);
	} else {
		LOG_INF("Audio adjustments saved");
	}
}

void AppSettings::setLcdBacklight(uint8_t percent, bool persist)
{
	if (percent > 100U) {
		percent = 100U;
	}
	if (percent < kMinBacklightPercent) {
		percent = kMinBacklightPercent;
	}

	lcdBacklight_ = percent;

	if (!persist) {
		return;
	}

	int rc = settings_save_one(kLcdBacklightKey, &lcdBacklight_, sizeof(lcdBacklight_));
	if (rc != 0) {
		LOG_ERR("Cannot save LCD backlight (%d)", rc);
	} else {
		LOG_INF("LCD backlight saved: %u%%", lcdBacklight_);
	}
}

void AppSettings::setBacklightPercent(unsigned int percent) /* 0..100 */
{
#if APP_SETTINGS_HAS_LCD_BACKLIGHT
	if (!pwm_is_ready_dt(&kBacklight)) {
		return;
	}
	if (percent < kMinBacklightPercent) {
		percent = kMinBacklightPercent;
	}

	/* linear map: slider floor -> kMinBacklightDuty, 100 -> 100 */
	unsigned int duty;
	if (percent >= 100U) {
		duty = 100U; /* pin held high, no PWM gaps */
	} else {
		duty = kMinBacklightDuty +
			((kMaxBacklightPwmDuty - kMinBacklightDuty) * (percent - kMinBacklightPercent)) /
			(99U - kMinBacklightPercent);
	}
	uint32_t pulse = (uint32_t)((uint64_t)kBacklight.period * duty / 100U);
	int err = pwm_set_pulse_dt(&kBacklight, pulse);

	LOG_DBG("Backlight pct=%u duty=%u pulse=%u err=%d", percent, duty, pulse, err);
	
//	LOG_INF("Backlight pct=%u duty=%u period=%u pulse=%u ready=%d",
//			percent, duty, kBacklight.period, pulse, pwm_is_ready_dt(&kBacklight));

#else
	ARG_UNUSED(percent);
#endif
}

extern "C" {

/* Helper for audio driver to get persisted settings */
struct AudioAdjustmentsSnapshot {
	uint8_t micGain;
	uint8_t headphoneGain;
	uint8_t speakerGain;
};

static AudioAdjustmentsSnapshot s_audioSnapshot;

const AudioAdjustmentsSnapshot *getAudioAdjustments(void)
{
	s_audioSnapshot.micGain = AppSettings::instance().audioAdjustments().micGain;
	s_audioSnapshot.headphoneGain = AppSettings::instance().audioAdjustments().headphoneGain;
	s_audioSnapshot.speakerGain = AppSettings::instance().audioAdjustments().speakerGain;
	return &s_audioSnapshot;
}

extern "C" const AudioAdjustmentsSnapshot *app_settings_getAudioAdjustments(void)
{
	return getAudioAdjustments();
}

static int app_settings_get(const char *key, char *val, int valLenMax)
{
	if (strcmp(key, "cal_done") != 0) {
		return -ENOENT;
	}
	if (valLenMax < 2) {
		return -ENOMEM;
	}

	val[0] = AppSettings::instance().calibrationDone() ? '1' : '0';
	val[1] = '\0';

	return 1;
}

static int app_settings_set(const char *key, size_t len, settings_read_cb readCb, void *cbArg)
{
	char value = '0';
	int rc;

	if (strcmp(key, "cal_done") != 0 || len == 0U) {
		return -ENOENT;
	}

	rc = readCb(cbArg, &value, 1);
	if (rc < 0) {
		return rc;
	}

	AppSettings::instance().setCalibrationDone(value == '1', false);
	return 0;
}

static int camera_settings_get(const char *key, char *val, int valLenMax)
{
	CameraAdjustments adjustments = AppSettings::instance().cameraAdjustments();

	if (strcmp(key, "adjust") != 0) {
		return -ENOENT;
	}
	if (valLenMax < (int)sizeof(adjustments)) {
		return -ENOMEM;
	}

	memcpy(val, &adjustments, sizeof(adjustments));
	return (int)sizeof(adjustments);
}

static int camera_settings_set(const char *key, size_t len, settings_read_cb readCb, void *cbArg)
{
	CameraAdjustments adjustments;
	int rc;

	if (strcmp(key, "adjust") != 0 || len < sizeof(adjustments)) {
		return -ENOENT;
	}

	rc = readCb(cbArg, &adjustments, sizeof(adjustments));
	if (rc < 0) {
		return rc;
	}
	if (rc < (int)sizeof(adjustments)) {
		return -EINVAL;
	}

	AppSettings::instance().setCameraAdjustments(adjustments, false);
	return 0;
}

static int audio_settings_get(const char *key, char *val, int valLenMax)
{
	AudioAdjustments adjustments = AppSettings::instance().audioAdjustments();

	if (strcmp(key, "adjust") != 0) {
		return -ENOENT;
	}
	if (valLenMax < (int)sizeof(adjustments)) {
		return -ENOMEM;
	}

	memcpy(val, &adjustments, sizeof(adjustments));
	return (int)sizeof(adjustments);
}

static int audio_settings_set(const char *key, size_t len, settings_read_cb readCb, void *cbArg)
{
	AudioAdjustments adjustments;
	int rc;

	if (strcmp(key, "adjust") != 0 || len < sizeof(adjustments)) {
		return -ENOENT;
	}

	rc = readCb(cbArg, &adjustments, sizeof(adjustments));
	if (rc < 0) {
		return rc;
	}
	if (rc < (int)sizeof(adjustments)) {
		return -EINVAL;
	}

	AppSettings::instance().setAudioAdjustments(adjustments, false);
	return 0;
}

static int lcd_settings_get(const char *key, char *val, int valLenMax)
{
	uint8_t backlight = AppSettings::instance().lcdBacklight();

	if (strcmp(key, "backlight") != 0) {
		return -ENOENT;
	}
	if (valLenMax < (int)sizeof(backlight)) {
		return -ENOMEM;
	}

	memcpy(val, &backlight, sizeof(backlight));
	return (int)sizeof(backlight);
}

static int lcd_settings_set(const char *key, size_t len, settings_read_cb readCb, void *cbArg)
{
	uint8_t backlight = AppSettings::defaultLcdBacklight();
	int rc;

	if (strcmp(key, "backlight") != 0 || len < sizeof(backlight)) {
		return -ENOENT;
	}

	rc = readCb(cbArg, &backlight, sizeof(backlight));
	if (rc < 0) {
		return rc;
	}
	if (rc < (int)sizeof(backlight)) {
		return -EINVAL;
	}
	LOG_INF("NVS loaded lcd/backlight = %u", backlight);
	AppSettings::instance().setLcdBacklight(backlight, false);
	return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(app_settings, "app", app_settings_get, app_settings_set, NULL,
			       NULL);
SETTINGS_STATIC_HANDLER_DEFINE(camera_settings, "camera", camera_settings_get,
			       camera_settings_set, NULL, NULL);
SETTINGS_STATIC_HANDLER_DEFINE(audio_settings, "audio", audio_settings_get,
			       audio_settings_set, NULL, NULL);
SETTINGS_STATIC_HANDLER_DEFINE(lcd_settings, "lcd", lcd_settings_get, lcd_settings_set, NULL,
			       NULL);
} /* extern "C" */
