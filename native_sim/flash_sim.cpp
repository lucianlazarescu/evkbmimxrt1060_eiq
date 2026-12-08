// flash_sim.cpp
#if defined(CONFIG_BOARD_NATIVE_SIM) && defined(CONFIG_FLASH_SIMULATOR)

#include <stdio.h>
#include <stdlib.h>

#include <zephyr/device.h>
#include <zephyr/drivers/flash.h>

#include "flash_sim.h"

namespace {

constexpr const char *kSimFlashFile = "/home/lucian/native_sim_flash.bin";
bool simFlashExitHookRegistered;

} /* namespace */

void save_sim_flash_on_exit(void)
{
	const struct device *dev = DEVICE_DT_GET(DT_INST(0, zephyr_sim_flash));
	uint8_t buf[CONFIG_FLASH_SIZE * 1024U];

	if (!device_is_ready(dev)) {
		return;
	}
	if (flash_read(dev, 0, buf, sizeof(buf)) != 0) {
		return;
	}

	FILE *fp = fopen(kSimFlashFile, "wb");
	if (fp == NULL) {
		return;
	}
	(void)fwrite(buf, 1, sizeof(buf), fp);
	(void)fclose(fp);
}

void load_sim_flash_at_boot(void)
{
	const struct device *dev = DEVICE_DT_GET(DT_INST(0, zephyr_sim_flash));
	uint8_t buf[CONFIG_FLASH_SIZE * 1024U];

	if (!simFlashExitHookRegistered) {
		simFlashExitHookRegistered = true;
		(void)atexit(save_sim_flash_on_exit);
	}

	if (!device_is_ready(dev)) {
		return;
	}

	FILE *fp = fopen(kSimFlashFile, "rb");
	if (fp == NULL) {
		return;
	}

	size_t n = fread(buf, 1, sizeof(buf), fp);
	(void)fclose(fp);
	if (n == 0) {
		return;
	}

	(void)flash_erase(dev, 0, sizeof(buf));
	(void)flash_write(dev, 0, buf, n);
}

#endif /* CONFIG_BOARD_NATIVE_SIM && CONFIG_FLASH_SIMULATOR */