#include <string.h>

#include "i2c.h"
#include "eeprom.h"
#include "FreeRTOS.h"
#include "task.h"

#define EEPROM_SLV_ADDR			(0x50)
#define MAC_START_ADDR			(0x00)
#define MAC_ADDR_HEADER_SIZE	(4u)
#define MAC_ADDR_SIZE			(6u)

static const uint8_t sc_mac_addr_header[MAC_ADDR_HEADER_SIZE] =
{
	0x00,	0x0C,	0x7B,	0x5A,
};

/*******************************************************************************
	EEPROM 初期化
*******************************************************************************/
fsp_err_t eeprom_init(void)
{
	fsp_err_t res;
	
	res = i2c_slave_addr_set(I2C_EEPROM, EEPROM_SLV_ADDR);
	
	return res;
}

/*******************************************************************************
	EEPROM 読み出し
*******************************************************************************/
fsp_err_t eeprom_read(uint8_t * buf, uint8_t addr, uint32_t size)
{
	fsp_err_t res;
	uint8_t i2c_sbuf[1];
	
	i2c_sbuf[0] = addr;
	
	res = i2c_access(I2C_EEPROM, i2c_sbuf, 1, buf, size, false, false);
		vTaskDelay(10);
	
	return res;
}

/*******************************************************************************
	EEPROM 書き込み
*******************************************************************************/
fsp_err_t eeprom_write(uint8_t * buf, uint8_t addr, uint32_t size)
{
	fsp_err_t res;
	uint8_t i2c_sbuf[2];
	uint8_t i;
	
	res = FSP_ERR_INVALID_ARGUMENT;
	
	for (i=0; i<(uint8_t)(size & 0x00ff); i++)
	{
		i2c_sbuf[0] = (uint8_t)(addr + i);
		i2c_sbuf[1] = buf[i];
		
		res = i2c_access(I2C_EEPROM, i2c_sbuf, 2, NULL, 0, false, false);
		vTaskDelay(10);
	}
	
	return res;
}

/*******************************************************************************
	MACアドレス 読み出し
*******************************************************************************/
fsp_err_t eeprom_macaddr_read(uint8_t * buf)
{
	fsp_err_t res;

	res = eeprom_read(buf, MAC_START_ADDR, MAC_ADDR_SIZE);
	vTaskDelay(10);
	
	return res;
}

/*******************************************************************************
	MACアドレス 書き込み
*******************************************************************************/
fsp_err_t eeprom_macaddr_write(uint8_t * buf)
{
	fsp_err_t res;
    uint8_t sbuf[MAC_ADDR_SIZE];
    uint8_t rbuf[MAC_ADDR_SIZE];
	
	memcpy(&sbuf[0], sc_mac_addr_header, MAC_ADDR_HEADER_SIZE);
	memcpy(&sbuf[MAC_ADDR_HEADER_SIZE], buf, (MAC_ADDR_SIZE - MAC_ADDR_HEADER_SIZE));
	
	res = eeprom_write(sbuf, MAC_START_ADDR, MAC_ADDR_SIZE);
	
	if (res == FSP_SUCCESS)
	{
		res = eeprom_read(rbuf, MAC_START_ADDR, MAC_ADDR_SIZE);
	}
	
	if (res == FSP_SUCCESS)
	{
		if (memcmp(sbuf, rbuf, MAC_ADDR_SIZE) != 0)
		{
			res = FSP_ERR_WRITE_FAILED;
		}
	}
	
	return res;
}

