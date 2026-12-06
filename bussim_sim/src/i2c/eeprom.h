

#ifndef EEPROM_H
#define EEPROM_H

#include "hal_data.h"
#include "i2c.h"

extern fsp_err_t eeprom_init(void);

extern fsp_err_t eeprom_read(uint8_t * buf, uint8_t addr, uint32_t size);
extern fsp_err_t eeprom_write(uint8_t * buf, uint8_t addr, uint32_t size);

extern fsp_err_t eeprom_macaddr_read(uint8_t * buf);
extern fsp_err_t eeprom_macaddr_write(uint8_t * buf);


#endif //EEPROM_H

