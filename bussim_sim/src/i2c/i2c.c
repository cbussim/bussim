#include "net_thread.h"
#include "i2c.h"

static uint32_t slave_addr[I2C_CH_MAX];

volatile uint32_t s_i2c_callback_event;

/*******************************************************************************
	I2C 初期化
*******************************************************************************/
fsp_err_t i2c_init(void)
{
    fsp_err_t res;
    uint32_t i;
	
	res = R_SCI_B_I2C_Open(&g_i2c0_ctrl, &g_i2c0_cfg);
	
	for (i=0; i<I2C_CH_MAX; i++)
	{
		slave_addr[i] = 0;
	}
	
	return res;
}

/*******************************************************************************
	I2C 終了
*******************************************************************************/
fsp_err_t i2c_fin(void)
{
    fsp_err_t res;
	
	res = R_SCI_B_I2C_Close(&g_i2c0_ctrl);
	
	return res;
}


/*******************************************************************************
	I2C スレーブアドレスセット
*******************************************************************************/
fsp_err_t i2c_slave_addr_set(i2c_ch_t target, uint32_t addr)
{
    fsp_err_t res;
	
	if (target < I2C_CH_MAX)
	{
		slave_addr[target] = addr;
		res = FSP_SUCCESS;
	}
	else
	{
		res = FSP_ERR_INVALID_CHANNEL;
	}
	
	return res;
}

/*******************************************************************************
	I2C アクセス
*******************************************************************************/
fsp_err_t i2c_access(i2c_ch_t target, uint8_t *const p_src, uint32_t const s_size, uint8_t *const p_dest, uint32_t const r_size,  bool const write_restart, bool const read_restart)
{
	fsp_err_t res;
	uint32_t addr;
	
	if (target < I2C_CH_MAX)
	{
		addr = slave_addr[target];
		
		if (addr != 0)
		{
			res = FSP_SUCCESS;
		}
		else
		{
			res = FSP_ERR_NOT_OPEN;
		}
	}
	else
	{
		res = FSP_ERR_INVALID_CHANNEL;
	}
	
	if (res == FSP_SUCCESS)
	{
		res = R_SCI_B_I2C_SlaveAddressSet(&g_i2c0_ctrl, addr, I2C_MASTER_ADDR_MODE_7BIT);
	}
	
	if (res == FSP_SUCCESS)
	{
		if (s_size != 0)
		{
			s_i2c_callback_event = I2C_MASTER_EVENT_ABORTED;
			res = R_SCI_B_I2C_Write(&g_i2c0_ctrl, p_src, s_size, write_restart);
			
			while(I2C_MASTER_EVENT_TX_COMPLETE != s_i2c_callback_event)
			{
				__NOP();
			}
		}
	}
	
	if (res == FSP_SUCCESS)
	{
		if (r_size != 0)
		{
			s_i2c_callback_event = I2C_MASTER_EVENT_ABORTED;
			res = R_SCI_B_I2C_Read(&g_i2c0_ctrl, p_dest, r_size, read_restart);
			
			while(I2C_MASTER_EVENT_RX_COMPLETE != s_i2c_callback_event)
			{
				__NOP();
			}
		}
	}
	
	return res;
}

void sci_i2c_master_callback(i2c_master_callback_args_t *p_args)
{
    s_i2c_callback_event = p_args->event;
}

