/*
 * Application UI: main menu, Config (download/calibration) and FOTA screen.
 *
 * All LVGL objects are owned by the thread that calls FotaUi::process().
 * The FOTA and network callbacks only publish state through atomics.
 */

#ifndef FOTA_UI_H_
#define FOTA_UI_H_

#include <stdint.h>

#include <lvgl.h>
#include <zephyr/mgmt/fota_http.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/sys/atomic.h>

#include "app_settings.h"
#include "tflm_app.h"

class FotaUi {
public:
	static FotaUi &instance();

	/** Build all screens and register for network status events. */
	void init();

	/** Consume callback state and refresh the widgets. Call from the LVGL thread. */
	void process();

	/** Requeue the displayed camera buffer after lv_timer_handler(). */
	void afterDraw();

	/** Start a download using the URL currently shown in the UI. */
	void startDownload(bool autoStarted = false);

	/** Current network state, used by the calibration overlay too. */
	bool networkUp() const;

	/* Internal: called by the C callback trampolines in fota_ui.cpp. */
	void onProgress(const struct fota_http_progress *progress);
	void onDone(int result);
	void onL4Event(uint64_t mgmtEvent);
	void onDownloadClicked();
	void onCancelClicked();
	void onApplyClicked(bool permanent);
	void onConfirmClicked();
	void onRebootClicked();
	void onCalibrateClicked();
	void onKeyboardToggleClicked();
	void onKeyboardDone();
	void onConfigClicked();
	void onFunc1Clicked();
	void onFunc2Clicked();
	void onBackClicked();
	void onOpenDownloadClicked();
#if defined(CONFIG_VIDEO)
	void onCameraSettingsClicked();
	void onCameraSettingsOpenClicked();
	void onCameraSettingChanged(CameraAdjustment adjustment, int value);
	void onCameraSettingReleased(CameraAdjustment adjustment);
	void onCameraSettingsResetClicked();
	void onCameraSettingsCloseClicked();
#endif

	/* Audio settings */
	void onAudioSettingsClicked();
	void onAudioSettingsOpenClicked();
	void onAudioSettingChanged(AudioAdjustment adjustment, int value);
	void onAudioSettingReleased(AudioAdjustment adjustment);
	void onAudioSettingsResetClicked();
	void onAudioSettingsCloseClicked();

	/* LCD backlight settings */
	void onLcdSettingsOpenClicked();
	void onLcdBacklightChanged(int value);
	void onLcdBacklightReleased();
	void onLcdSettingsCloseClicked();

private:
	enum class State {
		NetDown,
		Idle,
		Downloading,
		Stored,
		TestImage,
		Applied,
		Error,
	};

	enum class Screen {
		MainMenu,
		ConfigMenu,
		Download,
		Func1,
		Func2,
	};

	bool netUp() const;
	static const char *defaultUrl();
	static void formatVersion(const struct mcuboot_img_sem_ver *v, char *buf, size_t len);
	static const char *fotaStatusText(int rc);
	static void setEnabled(lv_obj_t *obj, bool enabled);

	void updateVersionLabel();
	void updateCalibrationLabel();
	bool secondaryHoldsRunningVersion();
	void refreshControls();
	void setState(State state, const char *status);
	void hideKeyboard();
	void createKeyboard();
	void showScreen(Screen screen);
#if defined(CONFIG_VIDEO)
	void showCameraSettings(bool show);
	void updateCameraSettingLabels();
	static const char *cameraSettingText(CameraAdjustment adjustment, int value,
					     char *buf, size_t len);
	void createCameraSettingsPanel(lv_obj_t *parent);
#endif

	/* Audio settings */
	void showAudioSettings(bool show);
	void updateAudioSettingLabels();
	static const char *audioSettingText(AudioAdjustment adjustment, int value,
					    char *buf, size_t len);
	void createAudioSettingsPanel(lv_obj_t *parent);

	/* LCD backlight settings */
	void showLcdSettings(bool show);
	void updateLcdSettingLabel();
	void createLcdSettingsPanel(lv_obj_t *parent);

	void createNetLabel(lv_obj_t *parent, Screen screen);
	void updateNetLabels();
	lv_obj_t *createButton(lv_obj_t *parent, const char *text, int x, int y, int w, int h,
			       lv_event_cb_t cb, void *userData = NULL);
	void buildMainMenu();
	void buildConfigMenu();
	void buildDownloadScreen();
	void buildFunc2Screen();
	void updateFunc2Labels();
	void buildFuncScreen(Screen screen, const char *title, const char *text);
	void buildScreens();
	void processActiveFeature();
	void handleDone(int rc);

	State state_;
	Screen currentScreen_;

	/* Published by non-LVGL threads. */
	atomic_t written_;
	atomic_t total_;
	atomic_t doneRc_;
	atomic_t donePending_;
	atomic_t netUp_;

	/* LVGL thread only from here on. */
	lv_obj_t *mainMenu_;
	lv_obj_t *configMenu_;
	lv_obj_t *downloadScreen_;
	lv_obj_t *func1Screen_;
	lv_obj_t *func2Screen_;
	lv_obj_t *func2StatusLabel_;
	lv_obj_t *func2KeywordLabel_;
	lv_obj_t *func2ConfidenceLabel_;
	lv_obj_t *func2BestLabel_;
	lv_obj_t *func2PeakLabel_;
	lv_obj_t *func2InferenceLabel_;
	TflmApp::Status lastKwsStatus_;
	bool kwsStatusShown_;

	static constexpr int kCameraSettingCount = 5;
#if defined(CONFIG_VIDEO)
	lv_obj_t *cameraImage_;
	lv_obj_t *cameraUnavailableLabel_;
	lv_obj_t *cameraSettingsPanel_;
	lv_obj_t *cameraSliders_[kCameraSettingCount];
	lv_obj_t *cameraValueLabels_[kCameraSettingCount];
#endif

	static constexpr int kAudioSettingCount = 3;
	lv_obj_t *audioSettingsPanel_;
	lv_obj_t *audioSliders_[kAudioSettingCount];
	lv_obj_t *audioValueLabels_[kAudioSettingCount];

	static constexpr int kScreenCount = 5;
	lv_obj_t *netLabels_[kScreenCount];
	lv_obj_t *versionLabel_;
	lv_obj_t *calLabel_;

	lv_obj_t *urlTa_;
	lv_obj_t *keyboard_;
	lv_obj_t *downloadBtn_;
	lv_obj_t *cancelBtn_;
	lv_obj_t *applyBtn_;
	lv_obj_t *permBtn_;
	lv_obj_t *confirmBtn_;
	lv_obj_t *rebootBtn_;
	lv_obj_t *bar_;
	lv_obj_t *progressLabel_;
	lv_obj_t *statusLabel_;

	lv_obj_t *lcdSettingsPanel_;
	lv_obj_t *lcdBacklightSlider_;
	lv_obj_t *lcdBacklightValueLabel_;

	bool netUpShown_;
	bool autoPending_;
	bool calDoneShown_;
	int lastPct_;
	size_t lastWritten_;

	struct net_mgmt_event_callback l4Cb_;
};

#endif /* FOTA_UI_H_ */
