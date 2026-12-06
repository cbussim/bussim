

#ifndef I2C_H
#define I2C_H

#include "r_i2c_master_api.h"


typedef enum e_i2c_ch_t
{
	I2C_TP,
	I2C_RL78,
	I2C_EEPROM,
	I2C_CH_MAX,
}i2c_ch_t;

extern fsp_err_t i2c_init(void);
extern fsp_err_t i2c_fin(void);
extern fsp_err_t i2c_slave_addr_set(i2c_ch_t target, uint32_t addr);
extern fsp_err_t i2c_access(i2c_ch_t target, uint8_t *const p_src, uint32_t const s_size, uint8_t *const p_dest, uint32_t const r_size,  bool const write_restart, bool const read_restart);
extern void sci_i2c_master_callback(i2c_master_callback_args_t *p_args);


#endif //I2C_H

