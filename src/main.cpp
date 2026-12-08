/*
 * Copyright (c) 2026 Espressif Systems (Shanghai) Co., Ltd.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/display.h>
#include <zephyr/kernel.h>

#include <lvgl.h>

#include <zephyr/logging/log.h>
#include <zephyr/mgmt/fota_http.h>

#include "app_settings.h"
#include "fota_ui.h"
#include "touch_cal_screen.h"

LOG_MODULE_REGISTER(main, LOG_LEVEL_INF);

#if defined(CONFIG_FOTA_HTTP_TLS)
static const unsigned char ca_certificate[] = {
#include "ca_cert.pem.inc"
	0x00,
};
#endif


int main(void)
{
	const struct device *display_dev;
	int ret;
	
#ifdef CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION
	static const char fw_version[] = CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION;
#else
	static const char fw_version[] = "sim-dev";
#endif

	LOG_INF("FOTA HTTP sample, image version %s", fw_version);

	AppSettings::instance().init();

	display_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
	if (!device_is_ready(display_dev)) {
		LOG_ERR("Display device not ready, aborting");
		return 0;
	}

	if (fota_http_confirm_pending()) {
		LOG_WRN("Running a test image, confirm it on the screen or with 'fota confirm'");
	} else {
		LOG_INF("Running a confirmed image");
	}

#if defined(CONFIG_FOTA_HTTP_TLS)
	if (fota_http_tls_add_ca(ca_certificate, sizeof(ca_certificate)) != 0) {
		LOG_ERR("Failed to register the CA certificate");
	}
#endif

	/*
	 * Camera and KWS hardware are not touched here. FotaUi initializes and
	 * starts Func1/Voice Detection only when the corresponding screen is opened.
	 */
	FotaUi::instance().init();

	lv_timer_handler();
	ret = display_blanking_off(display_dev);

	AppSettings::instance().setBacklightPercent(AppSettings::instance().lcdBacklight());
	
	if (ret < 0 && ret != -ENOSYS) {
		LOG_ERR("Failed to turn blanking off (error %d)", ret);
		return 0;
	}

	/*
	 * Calibrate only on the first boot. After that it is started from
	 * Config -> Calibration in the application menu.
	 */
	if (AppSettings::instance().calibrationDone()) {
		LOG_INF("Using the stored touch calibration");
	} else {
		LOG_INF("No stored calibration, opening the calibration screen");
		TouchCalScreen::instance().start();
	}

	LOG_INF("Use the touch screen to download and apply an image. "
		"The 'fota' shell commands remain available.");

	while (1) {
		TouchCalScreen::instance().process();
		FotaUi::instance().process();
		lv_timer_handler();
		FotaUi::instance().afterDraw();
		k_sleep(K_MSEC(10));
	}

	return 0;
}
