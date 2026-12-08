/*
 * Application UI (C++).
 *
 * Screens:
 *   Main menu -> Config -> Download / Calibration
 *             -> Camera (Func1) / Voice Detection (Func2)
 *
 * The download callbacks and the connection manager callbacks run on other
 * threads. They only publish counters/flags through atomics; every lv_* call
 * is made from FotaUi::init(), FotaUi::process() or an LVGL event callback,
 * all of which run on the thread that calls lv_timer_handler().
 */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <lvgl.h>
#include <zephyr/device.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/mgmt/fota_http.h>
#include <zephyr/net/conn_mgr_monitor.h>
#include <zephyr/net/net_event.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/reboot.h>

#include "app_settings.h"
#include "camera_preview.h"
#include "fota_ui.h"
#include "resistive_touch.h"
#include "tflm_app.h"
#include "touch_cal_screen.h"

static constexpr int kDimStartPercent = 85;   /* below this, dim in software */
static constexpr int kDimMaxOpa = 200;        /* 0..255, opacity at the slider floor, tune */
static lv_obj_t *dimOverlay;

static void applyDimOverlay(int percent)
{
	if (dimOverlay == NULL) {
		dimOverlay = lv_obj_create(lv_layer_top());
		lv_obj_remove_style_all(dimOverlay);
		lv_obj_set_size(dimOverlay, LV_PCT(100), LV_PCT(100));
		lv_obj_set_style_bg_color(dimOverlay, lv_color_black(), 0);
		lv_obj_set_clickable(dimOverlay, false);
		lv_obj_set_scrollable(dimOverlay, false);
	}

	int opa = 0;
	if (percent < kDimStartPercent) {
		opa = ((kDimStartPercent - percent) * kDimMaxOpa) /
		      (kDimStartPercent - (int)AppSettings::kMinBacklightPercent);
	}
	lv_obj_set_style_bg_opa(dimOverlay, (lv_opa_t)opa, 0);
}

LOG_MODULE_REGISTER(fota_ui, LOG_LEVEL_INF);

#if defined(CONFIG_BOARD_NATIVE_SIM)
extern "C" void wm8960SetMicGain(uint8_t gain)
{
	ARG_UNUSED(gain);
}

extern "C" void wm8960SetHeadphoneGain(uint8_t gain)
{
	ARG_UNUSED(gain);
}

extern "C" void wm8960SetSpeakerGain(uint8_t gain)
{
	ARG_UNUSED(gain);
}
#else
extern "C" void wm8960SetMicGain(uint8_t gain);
extern "C" void wm8960SetHeadphoneGain(uint8_t gain);
extern "C" void wm8960SetSpeakerGain(uint8_t gain);
#endif

namespace {

FotaUi fotaUi;

} /* namespace */

FotaUi &FotaUi::instance(void)
{
	return fotaUi;
}

/*
 * Zephyr, LVGL and the FOTA library take C function pointers. These
 * file-scope trampolines have C linkage and forward to the singleton above.
 */
extern "C" {

static void progress_cb(const struct fota_http_progress *progress, void *userData)
{
	ARG_UNUSED(userData);

	FotaUi::instance().onProgress(progress);
}

static void done_cb(int result, void *userData)
{
	ARG_UNUSED(userData);

	FotaUi::instance().onDone(result);
}

static void l4_event_handler(struct net_mgmt_event_callback *cb, uint64_t mgmtEvent,
			     struct net_if *iface)
{
	ARG_UNUSED(cb);
	ARG_UNUSED(iface);

	FotaUi::instance().onL4Event(mgmtEvent);
}

static void download_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onDownloadClicked();
}

static void cancel_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onCancelClicked();
}

static void apply_clicked(lv_event_t *e)
{
	FotaUi::instance().onApplyClicked(lv_event_get_user_data(e) != NULL);
}

static void confirm_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onConfirmClicked();
}

static void reboot_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onRebootClicked();
}

static void calibrate_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onCalibrateClicked();
}

static void keyboard_toggle_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onKeyboardToggleClicked();
}

static void keyboard_done_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onKeyboardDone();
}

static void config_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onConfigClicked();
}

static void func1_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onFunc1Clicked();
}

static void func2_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onFunc2Clicked();
}

static void back_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onBackClicked();
}

static void open_download_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onOpenDownloadClicked();
}

#if defined(CONFIG_VIDEO)
static void camera_settings_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onCameraSettingsClicked();
}

static void camera_settings_open_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onCameraSettingsOpenClicked();
}

static void camera_setting_value_changed(lv_event_t *e)
{
	lv_obj_t *slider = static_cast<lv_obj_t *>(lv_event_get_target(e));
	uint8_t id = (uint8_t)(uintptr_t)lv_event_get_user_data(e);

	FotaUi::instance().onCameraSettingChanged(static_cast<CameraAdjustment>(id),
						  lv_slider_get_value(slider));
}

static void camera_setting_released(lv_event_t *e)
{
	uint8_t id = (uint8_t)(uintptr_t)lv_event_get_user_data(e);

	FotaUi::instance().onCameraSettingReleased(static_cast<CameraAdjustment>(id));
}

static void camera_settings_reset_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onCameraSettingsResetClicked();
}

static void camera_settings_close_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onCameraSettingsCloseClicked();
}
#endif

static void audio_settings_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onAudioSettingsClicked();
}

static void audio_settings_open_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onAudioSettingsOpenClicked();
}

static void audio_setting_value_changed(lv_event_t *e)
{
	lv_obj_t *slider = static_cast<lv_obj_t *>(lv_event_get_target(e));
	uint8_t id = (uint8_t)(uintptr_t)lv_event_get_user_data(e);

	FotaUi::instance().onAudioSettingChanged(static_cast<AudioAdjustment>(id),
						  lv_slider_get_value(slider));
}

static void audio_setting_released(lv_event_t *e)
{
	uint8_t id = (uint8_t)(uintptr_t)lv_event_get_user_data(e);

	FotaUi::instance().onAudioSettingReleased(static_cast<AudioAdjustment>(id));
}

static void audio_settings_reset_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onAudioSettingsResetClicked();
}

static void audio_settings_close_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onAudioSettingsCloseClicked();
}

static void lcd_settings_open_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onLcdSettingsOpenClicked();
}

static void lcd_backlight_value_changed(lv_event_t *e)
{
	lv_obj_t *slider = static_cast<lv_obj_t *>(lv_event_get_target(e));

	FotaUi::instance().onLcdBacklightChanged(lv_slider_get_value(slider));
}

static void lcd_backlight_released(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onLcdBacklightReleased();
}

static void lcd_settings_close_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);

	FotaUi::instance().onLcdSettingsCloseClicked();
}

} /* extern "C" */

const char *FotaUi::defaultUrl(void)
{
	if (sizeof(CONFIG_SAMPLE_FOTA_HTTP_AUTO_URL) > 1) {
		return CONFIG_SAMPLE_FOTA_HTTP_AUTO_URL;
	}
	if (sizeof(CONFIG_SAMPLE_FOTA_HTTP_UI_URL) > 1) {
		return CONFIG_SAMPLE_FOTA_HTTP_UI_URL;
	}

	return "http://192.168.253.25:8000/zephyr.signed.bin";
}

void FotaUi::formatVersion(const struct mcuboot_img_sem_ver *v, char *buf, size_t len)
{
	snprintf(buf, len, "%u.%u.%u", (unsigned int)v->major, (unsigned int)v->minor,
		 (unsigned int)v->revision);
}

bool FotaUi::netUp(void) const
{
	return atomic_get(&netUp_) != 0;
}

bool FotaUi::networkUp(void) const
{
	return netUp();
}

void FotaUi::updateVersionLabel(void)
{
	struct mcuboot_img_header secondary;
	char slot1[28] = "none";
#ifdef CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION
	const char *img_ver = CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION;
#else
	const char *img_ver = "sim-dev";
#endif

	if (fota_http_get_image_header(0, &secondary) == 0) {
		formatVersion(&secondary.h.v1.sem_ver, slot1, sizeof(slot1));
	}

	lv_label_set_text_fmt(versionLabel_, "Run %s | Slot1 %s",
			      img_ver, slot1);
}

void FotaUi::updateCalibrationLabel(void)
{
	lv_label_set_text(calLabel_, AppSettings::instance().calibrationDone()
					     ? "Touch calibration: done"
					     : "Touch calibration: needed");
}

bool FotaUi::secondaryHoldsRunningVersion(void)
{
	struct mcuboot_img_header running;
	struct mcuboot_img_header secondary;

	if (boot_read_bank_header(boot_fetch_active_slot(), &running, sizeof(running)) != 0 ||
	    fota_http_get_image_header(0, &secondary) != 0) {
		return false;
	}

	return memcmp(&running.h.v1.sem_ver, &secondary.h.v1.sem_ver,
		      sizeof(running.h.v1.sem_ver)) == 0;
}

const char *FotaUi::fotaStatusText(int rc)
{
	switch (rc) {
	case 0:
		return "OK";
	case -EINVAL:
		return "Invalid URL or parameters";
	case -ENOTSUP:
		return "Unsupported URL scheme";
	case -ENODEV:
		return "No update slot for this image";
	case -EBUSY:
		return "Transfer already running";
	case -EBADMSG:
		return "Unexpected HTTP response";
	case -ELOOP:
		return "Too many redirects";
	case -ENODATA:
		return "Server sent an empty file";
	case -EMSGSIZE:
		return "Short transfer";
	case -ECANCELED:
		return "Download cancelled";
	case -ETIMEDOUT:
		return "Connection timed out - check URL/IP";
	case -ECONNREFUSED:
		return "Connection refused - check server/port";
	case -EHOSTUNREACH:
		return "Host unreachable - check network/IP";
	case -EILSEQ:
		return "SHA-256 mismatch";
	case -ENOEXEC:
		return "Not a valid MCUboot image";
	case -EPERM:
		return "Not confirmed or downgrade rejected";
	default:
		return strerror(rc < 0 ? -rc : rc);
	}
}

void FotaUi::setEnabled(lv_obj_t *obj, bool enabled)
{
	if (enabled) {
		lv_obj_remove_state(obj, LV_STATE_DISABLED);
	} else {
		lv_obj_add_state(obj, LV_STATE_DISABLED);
	}
}

void FotaUi::refreshControls(void)
{
	bool net = netUp();
	bool downloading = (state_ == State::Downloading);
	bool stored = (state_ == State::Stored);
	bool test = (state_ == State::TestImage);
	bool applied = (state_ == State::Applied);
	bool canDownload = (state_ == State::Idle || stored || state_ == State::Error);

	setEnabled(downloadBtn_, net && !downloading && canDownload);
	setEnabled(cancelBtn_, downloading);
	setEnabled(applyBtn_, !downloading && stored);
	setEnabled(permBtn_, !downloading && stored);
	setEnabled(confirmBtn_, !downloading && test);
	setEnabled(rebootBtn_, !downloading && (test || applied));
	setEnabled(urlTa_, !downloading);
}

void FotaUi::setState(State state, const char *status)
{
	state_ = state;

	if (status != NULL) {
		LOG_INF("FOTA UI: %s", status);
		lv_label_set_text(statusLabel_, status);
	}

	lv_obj_set_style_text_color(statusLabel_,
				    state == State::Error ? lv_color_make(255, 96, 96)
							  : lv_color_white(), 0);

	if (state != State::Downloading && state != State::NetDown) {
		updateVersionLabel();
	}
	refreshControls();
}

void FotaUi::onProgress(const struct fota_http_progress *progress)
{
	atomic_set(&written_, (atomic_val_t)progress->written);
	atomic_set(&total_, (atomic_val_t)progress->total);
}

void FotaUi::onDone(int result)
{
	atomic_set(&doneRc_, result);
	atomic_set(&donePending_, 1);
}

void FotaUi::onL4Event(uint64_t mgmtEvent)
{
	if (mgmtEvent == NET_EVENT_L4_CONNECTED) {
		atomic_set(&netUp_, 1);
	} else if (mgmtEvent == NET_EVENT_L4_DISCONNECTED) {
		atomic_set(&netUp_, 0);
	}
}

void FotaUi::hideKeyboard(void)
{
	if (keyboard_ != NULL) {
		lv_obj_set_hidden(keyboard_, true);
	}
}

void FotaUi::createKeyboard(void)
{
	if (keyboard_ != NULL) {
		return;
	}

	keyboard_ = lv_keyboard_create(downloadScreen_);
	lv_obj_set_size(keyboard_, ResistiveTouch::ScreenW, 128);
	lv_obj_align(keyboard_, LV_ALIGN_BOTTOM_MID, 0, 0);
	lv_keyboard_set_textarea(keyboard_, urlTa_);
	lv_obj_add_event_cb(keyboard_, keyboard_done_clicked, LV_EVENT_READY, NULL);
	lv_obj_add_event_cb(keyboard_, keyboard_done_clicked, LV_EVENT_CANCEL, NULL);
	lv_obj_set_hidden(keyboard_, true);
}

void FotaUi::onKeyboardToggleClicked(void)
{
	createKeyboard();

	if (lv_obj_is_hidden(keyboard_)) {
		lv_keyboard_set_textarea(keyboard_, urlTa_);
		lv_obj_set_hidden(keyboard_, false);
	} else {
		hideKeyboard();
	}
}

void FotaUi::onKeyboardDone(void)
{
	hideKeyboard();
}

void FotaUi::showScreen(Screen screen)
{
	lv_obj_t *target = mainMenu_;

	/*
	 * Hardware ownership is exclusive: stop the previous feature before the
	 * new one claims SAI/CSI or the shared camera/I2C pins. Camera and KWS
	 * initialization is deferred until their screen is actually opened.
	 */
	if (screen == Screen::Func1 && currentScreen_ != Screen::Func1) {
		TflmApp::instance().stop();
#if defined(CONFIG_VIDEO)		
		showCameraSettings(false);

		bool cameraReady = CameraPreview::instance().init();
		if (cameraReady) {
			cameraReady = CameraPreview::instance().start();
		}
		if (cameraUnavailableLabel_ != nullptr) {
			lv_obj_set_hidden(cameraUnavailableLabel_, cameraReady);
		}
		if (!cameraReady) {
			LOG_WRN("Could not start the OV7725 camera");
		}
#endif		
	} else if (screen == Screen::Func2 && currentScreen_ != Screen::Func2) {
#if defined(CONFIG_VIDEO)		
		showCameraSettings(false);
		CameraPreview::instance().stop();
#endif
		memset(&lastKwsStatus_, 0, sizeof(lastKwsStatus_));
		lastKwsStatus_.bestIndex = -1;
		lastKwsStatus_.detectedIndex = -1;
		kwsStatusShown_ = false;

		if (TflmApp::instance().start()) {
			if (func2StatusLabel_ != nullptr) {
				lv_label_set_text(func2StatusLabel_, "Status: listening");
			}
		} else {
			if (func2StatusLabel_ != nullptr) {
				lv_label_set_text(func2StatusLabel_,
						  "Status: microphone unavailable");
			}
			LOG_WRN("Could not start keyword spotting");
		}
	} else if (currentScreen_ == Screen::Func1 && screen != Screen::Func1) {
#if defined(CONFIG_VIDEO)		
		showCameraSettings(false);
		CameraPreview::instance().stop();
#endif		
	} else if (currentScreen_ == Screen::Func2 && screen != Screen::Func2) {
		TflmApp::instance().stop();
	}

	switch (screen) {
	case Screen::MainMenu:
		target = mainMenu_;
		break;
	case Screen::ConfigMenu:
		target = configMenu_;
		break;
	case Screen::Download:
		target = downloadScreen_;
		break;
	case Screen::Func1:
		target = func1Screen_;
		break;
	case Screen::Func2:
		target = func2Screen_;
		break;
	}

	currentScreen_ = screen;
	lv_screen_load(target);
}
#if defined(CONFIG_VIDEO)

const char *FotaUi::cameraSettingText(CameraAdjustment adjustment, int value, char *buf,
				      size_t len)
{
	if (adjustment == CameraAdjustment::Zoom) {
		unsigned int percent = (unsigned int)(((uint32_t)value * 100U + 128U) / 256U);

		snprintf(buf, len, "%u%%", percent);
	} else {
		snprintf(buf, len, "%u", (unsigned int)value);
	}

	return buf;
}

void FotaUi::updateCameraSettingLabels(void)
{
	static const CameraAdjustment adjustments[] = {
		CameraAdjustment::Brightness,
		CameraAdjustment::Contrast,
		CameraAdjustment::Saturation,
		CameraAdjustment::Sharpness,
		CameraAdjustment::Zoom,
	};
	CameraAdjustments stored = AppSettings::instance().cameraAdjustments();
	int values[kCameraSettingCount] = {
		stored.brightness,
		stored.contrast,
		stored.saturation,
		stored.sharpness,
		stored.zoom,
	};

	for (int i = 0; i < kCameraSettingCount; ++i) {
		char text[16];

		if (cameraValueLabels_[i] == nullptr) {
			continue;
		}

		cameraSettingText(adjustments[i], values[i], text, sizeof(text));
		lv_label_set_text(cameraValueLabels_[i], text);
	}
}

void FotaUi::showCameraSettings(bool show)
{
	if (cameraSettingsPanel_ == nullptr) {
		return;
	}

	if (show) {
		updateCameraSettingLabels();
		lv_obj_move_foreground(cameraSettingsPanel_);
		lv_obj_set_hidden(cameraSettingsPanel_, false);
	} else {
		lv_obj_set_hidden(cameraSettingsPanel_, true);
	}
}

void FotaUi::onCameraSettingsClicked(void)
{
	bool hidden = (cameraSettingsPanel_ == nullptr) || lv_obj_is_hidden(cameraSettingsPanel_);

	showCameraSettings(hidden);
}

void FotaUi::onCameraSettingsOpenClicked(void)
{
	showScreen(Screen::Func1);
	showCameraSettings(true);
}

void FotaUi::onCameraSettingChanged(CameraAdjustment adjustment, int value)
{
	uint8_t min = AppSettings::cameraMin(adjustment);
	uint8_t max = AppSettings::cameraMax(adjustment);
	uint8_t clamped;

	if (value < min) {
		clamped = min;
	} else if (value > max) {
		clamped = max;
	} else {
		clamped = (uint8_t)value;
	}

	/* Apply while dragging, but only save once the slider is released. */
	AppSettings::instance().setCameraAdjustment(adjustment, clamped, false);

	CameraAdjustments adjusted = AppSettings::instance().cameraAdjustments();
	if (adjustment == CameraAdjustment::Zoom) {
		if (cameraImage_ != nullptr) {
			lv_image_set_scale(cameraImage_, adjusted.zoom);
		}
	} else {
		CameraPreview::instance().applyAdjustments(adjusted);
	}

	updateCameraSettingLabels();
}

void FotaUi::onCameraSettingReleased(CameraAdjustment adjustment)
{
	CameraAdjustments adjusted = AppSettings::instance().cameraAdjustments();
	uint8_t value;

	switch (adjustment) {
	case CameraAdjustment::Brightness:
		value = adjusted.brightness;
		break;
	case CameraAdjustment::Contrast:
		value = adjusted.contrast;
		break;
	case CameraAdjustment::Saturation:
		value = adjusted.saturation;
		break;
	case CameraAdjustment::Sharpness:
		value = adjusted.sharpness;
		break;
	case CameraAdjustment::Zoom:
		value = adjusted.zoom;
		break;
	default:
		return;
	}

	AppSettings::instance().setCameraAdjustment(adjustment, value, true);
}

void FotaUi::onCameraSettingsResetClicked(void)
{
	CameraAdjustments defaults = AppSettings::defaultCameraAdjustments();
	int values[kCameraSettingCount] = {
		defaults.brightness,
		defaults.contrast,
		defaults.saturation,
		defaults.sharpness,
		defaults.zoom,
	};

	AppSettings::instance().setCameraAdjustments(defaults, true);
	CameraPreview::instance().applyAdjustments(defaults);

	if (cameraImage_ != nullptr) {
		lv_image_set_scale(cameraImage_, defaults.zoom);
	}

	for (int i = 0; i < kCameraSettingCount; ++i) {
		if (cameraSliders_[i] != nullptr) {
			lv_slider_set_value(cameraSliders_[i], values[i], LV_ANIM_OFF);
		}
	}

	updateCameraSettingLabels();
}

void FotaUi::onCameraSettingsCloseClicked(void)
{
	showCameraSettings(false);
}

void FotaUi::createCameraSettingsPanel(lv_obj_t *parent)
{
	static const char *const names[] = {
		"Brightness", "Contrast", "Saturation", "Sharpness", "Zoom",
	};
	static const CameraAdjustment adjustments[] = {
		CameraAdjustment::Brightness,
		CameraAdjustment::Contrast,
		CameraAdjustment::Saturation,
		CameraAdjustment::Sharpness,
		CameraAdjustment::Zoom,
	};
	CameraAdjustments stored = AppSettings::instance().cameraAdjustments();
	int values[kCameraSettingCount] = {
		stored.brightness,
		stored.contrast,
		stored.saturation,
		stored.sharpness,
		stored.zoom,
	};

	cameraSettingsPanel_ = lv_obj_create(parent);
	lv_obj_set_pos(cameraSettingsPanel_, 8, 36);
	lv_obj_set_size(cameraSettingsPanel_, 464, 224);
	lv_obj_set_style_pad_all(cameraSettingsPanel_, 8, 0);
	lv_obj_set_style_bg_color(cameraSettingsPanel_, lv_color_hex(0x101820), 0);
	lv_obj_set_style_bg_opa(cameraSettingsPanel_, LV_OPA_90, 0);
	lv_obj_set_style_border_width(cameraSettingsPanel_, 1, 0);
	lv_obj_set_style_text_color(cameraSettingsPanel_, lv_color_white(), 0);

	lv_obj_t *title = lv_label_create(cameraSettingsPanel_);
	lv_label_set_text(title, "Camera settings");

	for (int i = 0; i < kCameraSettingCount; ++i) {
		char text[16];
		lv_obj_t *label = lv_label_create(cameraSettingsPanel_);
		lv_obj_t *slider = lv_slider_create(cameraSettingsPanel_);
		lv_obj_t *valueLabel = lv_label_create(cameraSettingsPanel_);

		lv_obj_set_pos(label, 0, 30 + i * 29);
		lv_label_set_text(label, names[i]);

		lv_obj_set_pos(slider, 96, 28 + i * 29);
		lv_obj_set_size(slider, 250, 14);
		lv_obj_set_ext_click_area(slider, 10);
		lv_slider_set_range(slider, AppSettings::cameraMin(adjustments[i]),
				    AppSettings::cameraMax(adjustments[i]));
		lv_slider_set_value(slider, values[i], LV_ANIM_OFF);
		lv_obj_add_event_cb(slider, camera_setting_value_changed, LV_EVENT_VALUE_CHANGED,
				    (void *)(uintptr_t)static_cast<uint8_t>(adjustments[i]));
		lv_obj_add_event_cb(slider, camera_setting_released, LV_EVENT_RELEASED,
				    (void *)(uintptr_t)static_cast<uint8_t>(adjustments[i]));

		lv_obj_set_pos(valueLabel, 356, 30 + i * 29);
		lv_obj_set_width(valueLabel, 76);
		cameraSettingText(adjustments[i], values[i], text, sizeof(text));
		lv_label_set_text(valueLabel, text);

		cameraSliders_[i] = slider;
		cameraValueLabels_[i] = valueLabel;
	}

	lv_obj_t *resetBtn = createButton(cameraSettingsPanel_, "Reset", 0, 168, 96, 36,
					  camera_settings_reset_clicked, NULL);
	lv_obj_t *closeBtn = createButton(cameraSettingsPanel_, "Close", 348, 168, 96, 36,
					  camera_settings_close_clicked, NULL);
	lv_obj_set_ext_click_area(resetBtn, 14);
	lv_obj_set_ext_click_area(closeBtn, 14);

	lv_obj_set_hidden(cameraSettingsPanel_, true);
}

#endif
/* Audio settings implementation */

void FotaUi::showAudioSettings(bool show)
{
	if (audioSettingsPanel_ == nullptr) {
		return;
	}

	if (show) {
		updateAudioSettingLabels();
		lv_obj_move_foreground(audioSettingsPanel_);
		lv_obj_set_hidden(audioSettingsPanel_, false);
	} else {
		lv_obj_set_hidden(audioSettingsPanel_, true);
	}
}

const char *FotaUi::audioSettingText(AudioAdjustment adjustment, int value, char *buf,
				     size_t len)
{
	switch (adjustment) {
	case AudioAdjustment::MicGain:
		snprintf(buf, len, "0x%02X (%d%%)", value, (value * 100) / 63);
		break;
	case AudioAdjustment::HeadphoneGain:
	case AudioAdjustment::SpeakerGain:
		snprintf(buf, len, "0x%02X (%d%%)", value, (value * 100) / 127);
		break;
	default:
		snprintf(buf, len, "%d", value);
		break;
	}
	return buf;
}

void FotaUi::updateAudioSettingLabels(void)
{
	static const AudioAdjustment adjustments[] = {
		AudioAdjustment::MicGain,
		AudioAdjustment::HeadphoneGain,
		AudioAdjustment::SpeakerGain,
	};
	AudioAdjustments stored = AppSettings::instance().audioAdjustments();
	int values[kAudioSettingCount] = {
		stored.micGain,
		stored.headphoneGain,
		stored.speakerGain,
	};

	for (int i = 0; i < kAudioSettingCount; ++i) {
		char text[16];

		if (audioValueLabels_[i] == nullptr) {
			continue;
		}

		audioSettingText(adjustments[i], values[i], text, sizeof(text));
		lv_label_set_text(audioValueLabels_[i], text);
	}
}

void FotaUi::onAudioSettingsClicked(void)
{
	bool hidden = (audioSettingsPanel_ == nullptr) || lv_obj_is_hidden(audioSettingsPanel_);

	if (hidden) {
		/* Keep LVGL responsive while the user adjusts audio controls. */
		TflmApp::instance().stop();
		showAudioSettings(true);
	} else {
		showAudioSettings(false);
		if (currentScreen_ == Screen::Func2) {
			TflmApp::instance().start();
		}
	}
}

void FotaUi::onAudioSettingsOpenClicked(void)
{
	showScreen(Screen::Func2);
	/* showScreen starts KWS on Func2; pause it while the settings overlay is open. */
	TflmApp::instance().stop();
	showAudioSettings(true);
}

void FotaUi::onAudioSettingChanged(AudioAdjustment adjustment, int value)
{
	uint8_t min = AppSettings::audioMin(adjustment);
	uint8_t max = AppSettings::audioMax(adjustment);
	uint8_t clamped;

	if (value < min) {
		clamped = min;
	} else if (value > max) {
		clamped = max;
	} else {
		clamped = (uint8_t)value;
	}

	/* Apply while dragging, but only save once the slider is released. */
	AppSettings::instance().setAudioAdjustment(adjustment, clamped, false);

	/* Apply to WM8960 immediately for live feedback */
	AudioAdjustments adjusted = AppSettings::instance().audioAdjustments();
	if (adjustment == AudioAdjustment::MicGain) {
		wm8960SetMicGain(adjusted.micGain);
	} else if (adjustment == AudioAdjustment::HeadphoneGain) {
		wm8960SetHeadphoneGain(adjusted.headphoneGain);
	} else if (adjustment == AudioAdjustment::SpeakerGain) {
		wm8960SetSpeakerGain(adjusted.speakerGain);
	}

	updateAudioSettingLabels();
}

void FotaUi::onAudioSettingReleased(AudioAdjustment adjustment)
{
	AudioAdjustments adjusted = AppSettings::instance().audioAdjustments();
	uint8_t value;

	switch (adjustment) {
	case AudioAdjustment::MicGain:
		value = adjusted.micGain;
		break;
	case AudioAdjustment::HeadphoneGain:
		value = adjusted.headphoneGain;
		break;
	case AudioAdjustment::SpeakerGain:
		value = adjusted.speakerGain;
		break;
	default:
		return;
	}

	AppSettings::instance().setAudioAdjustment(adjustment, value, true);
}

void FotaUi::onAudioSettingsResetClicked(void)
{
	AudioAdjustments defaults = AppSettings::defaultAudioAdjustments();
	int values[kAudioSettingCount] = {
		defaults.micGain,
		defaults.headphoneGain,
		defaults.speakerGain,
	};

	AppSettings::instance().setAudioAdjustments(defaults, true);

	/* Apply to WM8960 */
	wm8960SetMicGain(defaults.micGain);
	wm8960SetHeadphoneGain(defaults.headphoneGain);
	wm8960SetSpeakerGain(defaults.speakerGain);

	for (int i = 0; i < kAudioSettingCount; ++i) {
		if (audioSliders_[i] != nullptr) {
			lv_slider_set_value(audioSliders_[i], values[i], LV_ANIM_OFF);
		}
	}

	updateAudioSettingLabels();
}

void FotaUi::onAudioSettingsCloseClicked(void)
{
	showAudioSettings(false);
	if (currentScreen_ == Screen::Func2) {
		TflmApp::instance().start();
	}
}

void FotaUi::createNetLabel(lv_obj_t *parent, Screen screen)
{
	lv_obj_t *label = lv_label_create(parent);

	lv_obj_set_width(label, 106);
	lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_RIGHT, 0);
	lv_obj_align(label, LV_ALIGN_TOP_RIGHT, -8, 4);
	lv_label_set_text(label, netUp() ? "NET OK" : "NO NET");

	netLabels_[static_cast<int>(screen)] = label;
}

void FotaUi::updateNetLabels(void)
{
	const char *text = netUp() ? "NET OK" : "NO NET";

	for (lv_obj_t *label : netLabels_) {
		if (label != NULL) {
			lv_label_set_text(label, text);
		}
	}
}

void FotaUi::onConfigClicked(void)
{
	showScreen(Screen::ConfigMenu);
}

void FotaUi::onFunc1Clicked(void)
{
	showScreen(Screen::Func1);
}

void FotaUi::onFunc2Clicked(void)
{
	showScreen(Screen::Func2);
}

void FotaUi::onOpenDownloadClicked(void)
{
	showScreen(Screen::Download);
}

void FotaUi::onBackClicked(void)
{
	LOG_INF("Back clicked from screen %d", static_cast<int>(currentScreen_));

	switch (currentScreen_) {
	case Screen::Download:
		showScreen(Screen::ConfigMenu);
		break;
	case Screen::ConfigMenu:
	case Screen::Func1:
	case Screen::Func2:
	default:
		showScreen(Screen::MainMenu);
		break;
	}
}

void FotaUi::startDownload(bool autoStarted)
{
	struct fota_http_download_params params = {};
	int rc;

	params.url = lv_textarea_get_text(urlTa_);
	params.progress_cb = progress_cb;
#if defined(CONFIG_FOTA_HTTP_RESUME)
	params.resume = true;
#endif

	if (state_ == State::Downloading) {
		return;
	}

	if (!netUp()) {
		setState(State::NetDown, "Network not connected");
		return;
	}

	if (fota_http_confirm_pending()) {
		setState(State::TestImage, "Confirm the running test image first");
		return;
	}

	/*
	 * This check came from the automatic-download path, where a second copy
	 * of the same version is pointless. A manual Download button must stay
	 * useful: in swap-using-offset layouts the secondary slot can still hold
	 * an old header even though no upgrade is pending, so do not block on it.
	 */
	if (autoStarted && secondaryHoldsRunningVersion()) {
		setState(State::Idle, "Secondary slot already holds this version");
		return;
	}

	hideKeyboard();
	atomic_set(&written_, 0);
	atomic_set(&total_, 0);
	lastPct_ = -1;
	lastWritten_ = SIZE_MAX;
	lv_bar_set_value(bar_, 0, LV_ANIM_OFF);
	lv_label_set_text(progressLabel_, "0 / 0 bytes");

	rc = fota_http_download_async(&params, done_cb);
	if (rc == 0) {
		LOG_INF("UI started download from %s", params.url);
		if (autoStarted) {
			showScreen(Screen::Download);
		}
		setState(State::Downloading, "Downloading...");
	} else {
		LOG_ERR("Cannot start download (%d): %s", rc, fotaStatusText(rc));
		setState(State::Error, fotaStatusText(rc));
	}
}

void FotaUi::onDownloadClicked(void)
{
	startDownload(false);
}

void FotaUi::onCancelClicked(void)
{
	int rc = fota_http_cancel();

	if (rc == 0) {
		setState(State::Downloading, "Cancelling...");
	} else if (rc != -EALREADY) {
		setState(State::Error, fotaStatusText(rc));
	}
}

void FotaUi::onApplyClicked(bool permanent)
{
	int rc = fota_http_apply(0, permanent);

	if (rc == 0) {
		setState(State::Applied,
			  permanent ? "Permanent upgrade set - reboot"
				    : "Test upgrade set - reboot, then confirm");
	} else {
		setState(State::Error, fotaStatusText(rc));
	}
}

void FotaUi::onConfirmClicked(void)
{
	int rc = fota_http_confirm(0);

	if (rc == 0) {
		setState(State::Idle, "Image confirmed");
	} else {
		setState(State::Error, fotaStatusText(rc));
	}
}

void FotaUi::onRebootClicked(void)
{
	sys_reboot(SYS_REBOOT_COLD);
}

void FotaUi::onCalibrateClicked(void)
{
	TouchCalScreen::instance().start();
}

lv_obj_t *FotaUi::createButton(lv_obj_t *parent, const char *text, int x, int y, int w, int h,
			       lv_event_cb_t cb, void *userData)
{
	lv_obj_t *btn = lv_button_create(parent);
	lv_obj_t *label = lv_label_create(btn);

	lv_obj_set_pos(btn, x, y);
	lv_obj_set_size(btn, w, h);
	lv_label_set_text(label, text);
	lv_obj_center(label);
	lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, userData);

	return btn;
}

void FotaUi::createAudioSettingsPanel(lv_obj_t *parent)
{
	static const char *const names[] = {
		"Mic Gain", "Headphone Gain", "Speaker Gain",
	};
	static const AudioAdjustment adjustments[] = {
		AudioAdjustment::MicGain,
		AudioAdjustment::HeadphoneGain,
		AudioAdjustment::SpeakerGain,
	};
	AudioAdjustments stored = AppSettings::instance().audioAdjustments();
	int values[kAudioSettingCount] = {
		stored.micGain,
		stored.headphoneGain,
		stored.speakerGain,
	};

	audioSettingsPanel_ = lv_obj_create(parent);
	lv_obj_set_pos(audioSettingsPanel_, 8, 36);
	lv_obj_set_size(audioSettingsPanel_, 464, 224);
	lv_obj_set_style_pad_all(audioSettingsPanel_, 8, 0);
	lv_obj_set_style_bg_color(audioSettingsPanel_, lv_color_hex(0x101820), 0);
	lv_obj_set_style_bg_opa(audioSettingsPanel_, LV_OPA_90, 0);
	lv_obj_set_style_border_width(audioSettingsPanel_, 1, 0);
	lv_obj_set_style_text_color(audioSettingsPanel_, lv_color_white(), 0);

	lv_obj_t *title = lv_label_create(audioSettingsPanel_);
	lv_label_set_text(title, "Audio settings (WM8960)");

	for (int i = 0; i < kAudioSettingCount; ++i) {
		char text[16];
		lv_obj_t *label = lv_label_create(audioSettingsPanel_);
		lv_obj_t *slider = lv_slider_create(audioSettingsPanel_);
		lv_obj_t *valueLabel = lv_label_create(audioSettingsPanel_);

		lv_obj_set_pos(label, 0, 30 + i * 29);
		lv_label_set_text(label, names[i]);

		lv_obj_set_pos(slider, 96, 28 + i * 29);
		lv_obj_set_size(slider, 250, 14);
		lv_obj_set_ext_click_area(slider, 10);
		lv_slider_set_range(slider, AppSettings::audioMin(adjustments[i]),
				    AppSettings::audioMax(adjustments[i]));
		lv_slider_set_value(slider, values[i], LV_ANIM_OFF);
		lv_obj_add_event_cb(slider, audio_setting_value_changed, LV_EVENT_VALUE_CHANGED,
				    (void *)(uintptr_t)static_cast<uint8_t>(adjustments[i]));
		lv_obj_add_event_cb(slider, audio_setting_released, LV_EVENT_RELEASED,
				    (void *)(uintptr_t)static_cast<uint8_t>(adjustments[i]));

		lv_obj_set_pos(valueLabel, 356, 30 + i * 29);
		lv_obj_set_width(valueLabel, 76);
		audioSettingText(adjustments[i], values[i], text, sizeof(text));
		lv_label_set_text(valueLabel, text);

		audioSliders_[i] = slider;
		audioValueLabels_[i] = valueLabel;
	}

	lv_obj_t *resetBtn = createButton(audioSettingsPanel_, "Reset", 0, 168, 96, 36,
					  audio_settings_reset_clicked, NULL);
	lv_obj_t *closeBtn = createButton(audioSettingsPanel_, "Close", 348, 168, 96, 36,
					  audio_settings_close_clicked, NULL);
	lv_obj_set_ext_click_area(resetBtn, 14);
	lv_obj_set_ext_click_area(closeBtn, 14);

	lv_obj_set_hidden(audioSettingsPanel_, true);
}

void FotaUi::updateLcdSettingLabel(void)
{
	char text[16];
	uint8_t pct = AppSettings::instance().lcdBacklight();

	if (lcdBacklightValueLabel_ == nullptr) {
		return;
	}

	snprintf(text, sizeof(text), "%u%%", (unsigned int)pct);
	lv_label_set_text(lcdBacklightValueLabel_, text);
}

void FotaUi::showLcdSettings(bool show)
{
	if (lcdSettingsPanel_ == nullptr) {
		return;
	}

	if (show) {
		uint8_t pct = AppSettings::instance().lcdBacklight();

		if (lcdBacklightSlider_ != nullptr) {
			lv_slider_set_value(lcdBacklightSlider_, pct, LV_ANIM_OFF);
		}
		updateLcdSettingLabel();
		lv_obj_move_foreground(lcdSettingsPanel_);
		lv_obj_set_hidden(lcdSettingsPanel_, false);
	} else {
		lv_obj_set_hidden(lcdSettingsPanel_, true);
	}
}

void FotaUi::onLcdSettingsOpenClicked(void)
{
	bool hidden = (lcdSettingsPanel_ == nullptr) || lv_obj_is_hidden(lcdSettingsPanel_);

	showLcdSettings(hidden);
}

void FotaUi::onLcdBacklightChanged(int value)
{
	uint8_t clamped;

	if (value < (int)AppSettings::kMinBacklightPercent) {
		clamped = AppSettings::kMinBacklightPercent;
	} else if (value > 100) {
		clamped = 100U;
	} else {
		clamped = (uint8_t)value;
	}

	AppSettings::instance().setLcdBacklight(clamped, false);
	AppSettings::instance().setBacklightPercent(clamped);
	applyDimOverlay(clamped);
	updateLcdSettingLabel();
}

void FotaUi::onLcdBacklightReleased(void)
{
	AppSettings::instance().setLcdBacklight(AppSettings::instance().lcdBacklight(), true);
}

void FotaUi::onLcdSettingsCloseClicked(void)
{
	showLcdSettings(false);
}

void FotaUi::createLcdSettingsPanel(lv_obj_t *parent)
{
	uint8_t initialPct = AppSettings::instance().lcdBacklight();
	char text[16];

	lcdSettingsPanel_ = lv_obj_create(parent);
	lv_obj_set_pos(lcdSettingsPanel_, 8, 36);
	lv_obj_set_size(lcdSettingsPanel_, 464, 224);
	lv_obj_set_style_pad_all(lcdSettingsPanel_, 8, 0);
	lv_obj_set_style_bg_color(lcdSettingsPanel_, lv_color_hex(0x101820), 0);
	lv_obj_set_style_bg_opa(lcdSettingsPanel_, LV_OPA_90, 0);
	lv_obj_set_style_border_width(lcdSettingsPanel_, 1, 0);
	lv_obj_set_style_text_color(lcdSettingsPanel_, lv_color_white(), 0);

	lv_obj_t *title = lv_label_create(lcdSettingsPanel_);
	lv_label_set_text(title, "LCD backlight");

	lv_obj_t *label = lv_label_create(lcdSettingsPanel_);
	lv_obj_set_pos(label, 0, 76);
	lv_label_set_text(label, "Brightness");

	lcdBacklightSlider_ = lv_slider_create(lcdSettingsPanel_);
	lv_obj_set_pos(lcdBacklightSlider_, 96, 74);
	lv_obj_set_size(lcdBacklightSlider_, 250, 14);
	lv_obj_set_ext_click_area(lcdBacklightSlider_, 10);
	lv_slider_set_range(lcdBacklightSlider_, AppSettings::kMinBacklightPercent, 100);
	lv_slider_set_value(lcdBacklightSlider_, initialPct, LV_ANIM_OFF);
	lv_obj_add_event_cb(lcdBacklightSlider_, lcd_backlight_value_changed,
			    LV_EVENT_VALUE_CHANGED, NULL);
	lv_obj_add_event_cb(lcdBacklightSlider_, lcd_backlight_released,
			    LV_EVENT_RELEASED, NULL);

	lcdBacklightValueLabel_ = lv_label_create(lcdSettingsPanel_);
	lv_obj_set_pos(lcdBacklightValueLabel_, 356, 76);
	lv_obj_set_width(lcdBacklightValueLabel_, 76);
	snprintf(text, sizeof(text), "%u%%", (unsigned int)initialPct);
	lv_label_set_text(lcdBacklightValueLabel_, text);

	lv_obj_t *closeBtn = createButton(lcdSettingsPanel_, "Close", 348, 168, 96, 36,
					  lcd_settings_close_clicked, NULL);
	lv_obj_set_ext_click_area(closeBtn, 14);

	lv_obj_set_hidden(lcdSettingsPanel_, true);
}

void FotaUi::buildMainMenu(void)
{
	lv_obj_t *title;
	lv_obj_t *hint;

	mainMenu_ = lv_obj_create(NULL);
	lv_obj_set_style_pad_all(mainMenu_, 0, 0);
	lv_obj_set_size(mainMenu_, ResistiveTouch::ScreenW, ResistiveTouch::ScreenH);

	title = lv_label_create(mainMenu_);
	lv_obj_set_pos(title, 8, 6);
	lv_label_set_text(title, "Application Menu");

	createNetLabel(mainMenu_, Screen::MainMenu);

	versionLabel_ = lv_label_create(mainMenu_);
	lv_obj_set_pos(versionLabel_, 8, 28);
	updateVersionLabel();

	calLabel_ = lv_label_create(mainMenu_);
	lv_obj_set_pos(calLabel_, 8, 48);
	updateCalibrationLabel();

	createButton(mainMenu_, "CONFIG", 8, 96, 144, 52, config_clicked, NULL);
	createButton(mainMenu_, "CAMERA", 168, 96, 144, 52, func1_clicked, NULL);
	createButton(mainMenu_, "Voice\nDetection", 328, 96, 144, 52, func2_clicked, NULL);

	hint = lv_label_create(mainMenu_);
	lv_obj_set_pos(hint, 8, 236);
	lv_obj_set_width(hint, ResistiveTouch::ScreenW - 16);
	lv_label_set_text(hint, "Select a feature to continue");
}

void FotaUi::buildConfigMenu(void)
{
	lv_obj_t *title;

	configMenu_ = lv_obj_create(NULL);
	lv_obj_set_style_pad_all(configMenu_, 0, 0);
	lv_obj_set_size(configMenu_, ResistiveTouch::ScreenW, ResistiveTouch::ScreenH);

	title = lv_label_create(configMenu_);
	lv_obj_set_pos(title, 8, 8);
	lv_label_set_text(title, "Config");

	createNetLabel(configMenu_, Screen::ConfigMenu);

	createButton(configMenu_, "CALIBRATION", 8, 64, 220, 44, calibrate_clicked, NULL);
	createButton(configMenu_, "DOWNLOAD", 244, 64, 220, 44, open_download_clicked, NULL);
#if defined(CONFIG_VIDEO)	
	createButton(configMenu_, "CAMERA SETTINGS", 8, 116, 220, 44,
		     camera_settings_open_clicked, NULL);
#endif			 
	createButton(configMenu_, "AUDIO SETTINGS", 244, 116, 220, 44,
		     audio_settings_open_clicked, NULL);
	createButton(configMenu_, "LCD", 8, 168, 220, 44, lcd_settings_open_clicked, NULL);
	createButton(configMenu_, "Back", 8, 220, 120, 36, back_clicked, NULL);

	createLcdSettingsPanel(configMenu_);
}

void FotaUi::buildDownloadScreen(void)
{
	lv_obj_t *title;

	downloadScreen_ = lv_obj_create(NULL);
	lv_obj_set_style_pad_all(downloadScreen_, 0, 0);
	lv_obj_set_size(downloadScreen_, ResistiveTouch::ScreenW, ResistiveTouch::ScreenH);

	createButton(downloadScreen_, "Back", 8, 4, 72, 28, back_clicked, NULL);

	title = lv_label_create(downloadScreen_);
	lv_obj_set_pos(title, 92, 6);
	lv_label_set_text(title, "Config / FOTA Download");

	createNetLabel(downloadScreen_, Screen::Download);

	urlTa_ = lv_textarea_create(downloadScreen_);
	lv_obj_set_pos(urlTa_, 8, 44);
	lv_obj_set_size(urlTa_, 350, 30);
	lv_textarea_set_one_line(urlTa_, true);
	lv_textarea_set_max_length(urlTa_, CONFIG_FOTA_HTTP_URL_MAX_LEN);
	lv_textarea_set_text(urlTa_, defaultUrl());

	createButton(downloadScreen_, "Keyboard", 366, 44, 106, 30, keyboard_toggle_clicked, NULL);

	downloadBtn_ = createButton(downloadScreen_, "Download", 8, 84, 110, 30,
				    download_clicked, NULL);
	cancelBtn_ = createButton(downloadScreen_, "Cancel", 124, 84, 110, 30,
				  cancel_clicked, NULL);
	applyBtn_ = createButton(downloadScreen_, "Apply test", 240, 84, 110, 30,
				 apply_clicked, NULL);
	permBtn_ = createButton(downloadScreen_, "Permanent", 356, 84, 116, 30,
				apply_clicked, (void *)(uintptr_t)1);

	confirmBtn_ = createButton(downloadScreen_, "Confirm", 8, 122, 220, 30,
				   confirm_clicked, NULL);
	rebootBtn_ = createButton(downloadScreen_, "Reboot", 236, 122, 236, 30,
				  reboot_clicked, NULL);

	bar_ = lv_bar_create(downloadScreen_);
	lv_obj_set_pos(bar_, 8, 162);
	lv_obj_set_size(bar_, ResistiveTouch::ScreenW - 16, 16);
	lv_bar_set_range(bar_, 0, 100);
	lv_bar_set_value(bar_, 0, LV_ANIM_OFF);

	progressLabel_ = lv_label_create(downloadScreen_);
	lv_obj_set_pos(progressLabel_, 8, 184);
	lv_label_set_text(progressLabel_, "0 / 0 bytes");

	statusLabel_ = lv_label_create(downloadScreen_);
	lv_obj_set_pos(statusLabel_, 8, 208);
	lv_obj_set_width(statusLabel_, ResistiveTouch::ScreenW - 16);
	lv_label_set_long_mode(statusLabel_, LV_LABEL_LONG_WRAP);
	lv_label_set_text(statusLabel_, "Starting...");
}

void FotaUi::updateFunc2Labels(void)
{
	TflmApp::Status status = lastKwsStatus_;
	char buf[96];

	if (!kwsStatusShown_) {
		return;
	}

	if (status.detected) {
		snprintf(buf, sizeof(buf), "Status: keyword detected");
		lv_label_set_text(func2StatusLabel_, buf);
		snprintf(buf, sizeof(buf), "Detected: %s",
			 TflmApp::label(status.detectedIndex));
		lv_label_set_text(func2KeywordLabel_, buf);
		snprintf(buf, sizeof(buf), "Confidence: %u%%",
			 (unsigned int)(status.detectedScore * 100.0f));
		lv_label_set_text(func2ConfidenceLabel_, buf);
	} else {
		lv_label_set_text(func2StatusLabel_,
				  TflmApp::instance().running() ? "Status: listening"
								 : "Status: stopped");
		lv_label_set_text(func2KeywordLabel_, "Detected: none");
		lv_label_set_text(func2ConfidenceLabel_, "Confidence: --");
	}

	snprintf(buf, sizeof(buf), "Best: %s (%u%%)", TflmApp::label(status.bestIndex),
		 (unsigned int)(status.bestScore * 100.0f));
	lv_label_set_text(func2BestLabel_, buf);
	snprintf(buf, sizeof(buf), "Peak level: %u / 32768", (unsigned int)status.peak);
	lv_label_set_text(func2PeakLabel_, buf);
	snprintf(buf, sizeof(buf), "Inference: %d ms", status.inferenceMs);
	lv_label_set_text(func2InferenceLabel_, buf);
}

void FotaUi::buildFunc2Screen(void)
{
	lv_obj_t *screenObj = lv_obj_create(NULL);
	lv_obj_t *title;
	lv_obj_t *hint;
	lv_obj_t *adjustBtn = nullptr;

	lv_obj_set_style_pad_all(screenObj, 0, 0);
	lv_obj_set_size(screenObj, ResistiveTouch::ScreenW, ResistiveTouch::ScreenH);

	createButton(screenObj, "Back", 8, 4, 72, 28, back_clicked, NULL);

	title = lv_label_create(screenObj);
	lv_obj_set_pos(title, 184, 6);
	lv_label_set_text(title, "Voice Detection");

	createNetLabel(screenObj, Screen::Func2);

	adjustBtn = createButton(screenObj, "ADJUST", 88, 4, 88, 28,
				 audio_settings_clicked, NULL);
	lv_obj_move_foreground(adjustBtn);

	hint = lv_label_create(screenObj);
	lv_obj_set_pos(hint, 8, 42);
	lv_obj_set_width(hint, ResistiveTouch::ScreenW - 16);
	lv_label_set_text(hint,
			  "Speak: yes, no, up, down, left, right, on, off, stop, go");

	func2StatusLabel_ = lv_label_create(screenObj);
	lv_obj_set_pos(func2StatusLabel_, 16, 78);
	lv_obj_set_width(func2StatusLabel_, ResistiveTouch::ScreenW - 32);
	lv_label_set_text(func2StatusLabel_, "Status: stopped");

	func2KeywordLabel_ = lv_label_create(screenObj);
	lv_obj_set_pos(func2KeywordLabel_, 16, 108);
	lv_label_set_text(func2KeywordLabel_, "Detected: none");

	func2ConfidenceLabel_ = lv_label_create(screenObj);
	lv_obj_set_pos(func2ConfidenceLabel_, 16, 136);
	lv_label_set_text(func2ConfidenceLabel_, "Confidence: --");

	func2BestLabel_ = lv_label_create(screenObj);
	lv_obj_set_pos(func2BestLabel_, 16, 164);
	lv_label_set_text(func2BestLabel_, "Best: none (0%)");

	func2PeakLabel_ = lv_label_create(screenObj);
	lv_obj_set_pos(func2PeakLabel_, 16, 192);
	lv_label_set_text(func2PeakLabel_, "Peak level: 0 / 32768");

	func2InferenceLabel_ = lv_label_create(screenObj);
	lv_obj_set_pos(func2InferenceLabel_, 16, 220);
	lv_label_set_text(func2InferenceLabel_, "Inference: 0 ms");

	createAudioSettingsPanel(screenObj);

	func2Screen_ = screenObj;
}

void FotaUi::buildFuncScreen(Screen screen, const char *titleText, const char *bodyText)
{
	lv_obj_t *screenObj = lv_obj_create(NULL);
	lv_obj_t *title;
	lv_obj_t *backBtn;
	lv_obj_t **target;

	if (screen == Screen::Func2) {
		buildFunc2Screen();
		return;
	}

	lv_obj_set_style_pad_all(screenObj, 0, 0);
	lv_obj_set_size(screenObj, ResistiveTouch::ScreenW, ResistiveTouch::ScreenH);

	backBtn = createButton(screenObj, "Back", 8, 4, 72, 40, back_clicked, NULL);

	title = lv_label_create(screenObj);
	lv_obj_set_pos(title, 184, 6);
	lv_label_set_text(title, titleText);

	createNetLabel(screenObj, screen);
#if defined(CONFIG_VIDEO)
	if (screen == Screen::Func1) {
		lv_obj_t *adjustBtn = nullptr;
		cameraImage_ = lv_image_create(screenObj);
		lv_obj_set_size(cameraImage_, CameraPreview::kWidth, CameraPreview::kHeight);
		lv_image_set_scale(cameraImage_, AppSettings::instance().cameraAdjustments().zoom);
		lv_obj_align(cameraImage_, LV_ALIGN_CENTER, 0, 8);
		lv_obj_set_clickable(cameraImage_, false);
		lv_obj_move_background(cameraImage_);
		lv_obj_move_foreground(backBtn);
		lv_obj_set_ext_click_area(backBtn, 8);

		adjustBtn = createButton(screenObj, "ADJUST", 88, 4, 88, 40,
					 camera_settings_clicked, NULL);
		lv_obj_move_foreground(adjustBtn);

		createCameraSettingsPanel(screenObj);
		CameraPreview::instance().setImageObject(cameraImage_);

		/* Hidden until Func1 is opened and lazy camera init has run. */
		cameraUnavailableLabel_ = lv_label_create(screenObj);
		lv_obj_set_width(cameraUnavailableLabel_, 320);
		lv_obj_set_style_text_align(cameraUnavailableLabel_, LV_TEXT_ALIGN_CENTER, 0);
		lv_label_set_text(cameraUnavailableLabel_, "Camera unavailable");
		lv_obj_align(cameraUnavailableLabel_, LV_ALIGN_CENTER, 0, 0);
		lv_obj_set_hidden(cameraUnavailableLabel_, true);
	} else
#endif		
	{
		lv_obj_t *body = lv_label_create(screenObj);

		lv_obj_set_width(body, 360);
		lv_obj_set_style_text_align(body, LV_TEXT_ALIGN_CENTER, 0);
		lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
		lv_label_set_text(body, bodyText);
		lv_obj_align(body, LV_ALIGN_CENTER, 0, 0);
	}

	target = (screen == Screen::Func1) ? &func1Screen_ : &func2Screen_;
	*target = screenObj;
}

void FotaUi::buildScreens(void)
{
	buildMainMenu();
	buildConfigMenu();
	buildDownloadScreen();
	buildFuncScreen(Screen::Func1, "Camera", "OV7725 640x480");
	buildFuncScreen(Screen::Func2, "Voice Detection", "Voice detection placeholder");

	showScreen(Screen::MainMenu);
}

void FotaUi::handleDone(int rc)
{
	if (rc == 0) {
		size_t written = fota_http_nvm_bytes_written();

		LOG_INF("UI download complete, %u bytes stored", (unsigned int)written);
		lv_label_set_text_fmt(progressLabel_, "%u bytes stored", (unsigned int)written);
		lv_bar_set_value(bar_, 100, LV_ANIM_OFF);
		lastPct_ = 100;
		setState(State::Stored, "Image stored - apply to boot it");
	} else {
		LOG_WRN("Download failed (%d)", rc);
		setState(State::Error, fotaStatusText(rc));
	}
}

void FotaUi::init(void)
{
	state_ = State::NetDown;
	currentScreen_ = Screen::MainMenu;
#if defined(CONFIG_VIDEO)	
	cameraImage_ = nullptr;
	cameraUnavailableLabel_ = nullptr;
	cameraSettingsPanel_ = nullptr;
	memset(cameraSliders_, 0, sizeof(cameraSliders_));
	memset(cameraValueLabels_, 0, sizeof(cameraValueLabels_));
#endif
	
	func2StatusLabel_ = nullptr;
	func2KeywordLabel_ = nullptr;
	func2ConfidenceLabel_ = nullptr;
	func2BestLabel_ = nullptr;
	func2PeakLabel_ = nullptr;
	func2InferenceLabel_ = nullptr;
	memset(&lastKwsStatus_, 0, sizeof(lastKwsStatus_));
	lastKwsStatus_.bestIndex = -1;
	lastKwsStatus_.detectedIndex = -1;
	kwsStatusShown_ = false;
	lastPct_ = -1;
	lastWritten_ = SIZE_MAX;
	netUpShown_ = false;
	autoPending_ = false;
	calDoneShown_ = AppSettings::instance().calibrationDone();
	
	lcdSettingsPanel_ = nullptr;
	lcdBacklightSlider_ = nullptr;
	lcdBacklightValueLabel_ = nullptr;

	applyDimOverlay(AppSettings::instance().lcdBacklight());

	CameraPreview::setSleep(true);
	net_mgmt_init_event_callback(&l4Cb_, l4_event_handler,
				     NET_EVENT_L4_CONNECTED | NET_EVENT_L4_DISCONNECTED);
	net_mgmt_add_event_callback(&l4Cb_);
	conn_mgr_mon_resend_status();

	buildScreens();

	if (fota_http_confirm_pending()) {
		setState(State::TestImage, "Test image running - confirm or reboot");
	} else if (secondaryHoldsRunningVersion()) {
		setState(State::Idle, "Secondary slot already holds this version");
	} else if (netUp()) {
		setState(State::Idle, "Network connected - ready");
	} else {
		setState(State::NetDown, "Waiting for the network");
	}

	autoPending_ = (sizeof(CONFIG_SAMPLE_FOTA_HTTP_AUTO_URL) > 1);
}

void FotaUi::processActiveFeature(void)
{
	if (CameraPreview::instance().streaming() && TflmApp::instance().running()) {
		LOG_ERR("Camera and audio active at the same time; releasing both features");
		TflmApp::instance().stop();
		CameraPreview::instance().stop();
	}

	/* Keyword spotting runs in its own thread (TflmApp); the UI only reads results. */
	if (currentScreen_ == Screen::Func1) {
		CameraPreview::instance().process();
	}
}

void FotaUi::afterDraw(void)
{
	if (currentScreen_ == Screen::Func1) {
		CameraPreview::instance().afterDraw();
	}
}

void FotaUi::process(void)
{
	bool net = netUp();
	bool calDone = AppSettings::instance().calibrationDone();
	size_t written;
	size_t total;
	int pct;

	if (calDone != calDoneShown_) {
		calDoneShown_ = calDone;
		updateCalibrationLabel();
	}

	if (net != netUpShown_) {
		netUpShown_ = net;
		updateNetLabels();

		if (net && state_ == State::NetDown) {
			setState(State::Idle, "Network connected - ready");
		} else if (!net && state_ == State::Idle) {
			setState(State::NetDown, "Network disconnected");
		} else {
			refreshControls();
		}
	}

	if (atomic_cas(&donePending_, 1, 0)) {
		handleDone((int)atomic_get(&doneRc_));
	}

	if (state_ == State::Downloading) {
		written = (size_t)atomic_get(&written_);
		total = (size_t)atomic_get(&total_);

		if (total == 0U) {
			/* Avoid reallocating the label text every 10 ms with no change */
			if (written != lastWritten_) {
				lastWritten_ = written;
				lv_label_set_text_fmt(progressLabel_, "Receiving %u bytes",
						      (unsigned int)written);
			}
		} else {
			pct = (int)(((uint64_t)written * 100U) / (uint64_t)total);
			if (pct > 100) {
				pct = 100;
			}
			if (pct != lastPct_) {
				lastPct_ = pct;
				lv_bar_set_value(bar_, pct, LV_ANIM_OFF);
				lv_label_set_text_fmt(progressLabel_,
						      "%u / %u bytes (%d%%)",
						      (unsigned int)written,
						      (unsigned int)total, pct);
			}
		}
	}

	processActiveFeature();

	TflmApp::Status kwsStatus;
	static bool s_kwsRunningShown;
	const bool kwsRunning = TflmApp::instance().running();

	if (TflmApp::instance().consumeStatus(&kwsStatus)) {
		lastKwsStatus_ = kwsStatus;
		kwsStatusShown_ = true;
		s_kwsRunningShown = kwsRunning;
		if (currentScreen_ == Screen::Func2) {
			updateFunc2Labels();
		}
	} else if (currentScreen_ == Screen::Func2 && kwsRunning != s_kwsRunningShown) {
		s_kwsRunningShown = kwsRunning;
		updateFunc2Labels();
	}

	if (autoPending_ && net) {
		autoPending_ = false;
		startDownload(true);
	}
}
