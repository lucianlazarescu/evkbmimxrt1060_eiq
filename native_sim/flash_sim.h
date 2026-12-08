#ifndef FLASH_SIM_H_
#define FLASH_SIM_H_

#if defined(CONFIG_BOARD_NATIVE_SIM) && defined(CONFIG_FLASH_SIMULATOR)

void save_sim_flash_on_exit(void);
void load_sim_flash_at_boot(void);

#endif /* CONFIG_BOARD_NATIVE_SIM && CONFIG_FLASH_SIMULATOR */
#endif /* FLASH_SIM_H_ */