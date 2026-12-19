/**
  *
  * Copyright (c) 2021 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */

#include "vl53l8cx_plugin_xtalk.h"
#include "outputs.h"

/* Send a plugin command and wait for its acknowledgement. */
static uint8_t _vl53l8cx_write_command(
		VL53L8CX_Configuration		*p_dev,
		uint16_t			address,
		const uint8_t			*data,
		uint16_t			size)
{
	uint8_t status;
	uint8_t timeout = 0;

	(void)memcpy(p_dev->temp_buffer, data, size);
	status = VL53L8CX_WrMulti(&(p_dev->platform), address, p_dev->temp_buffer, size);
	if(status != VL53L8CX_STATUS_OK)
	{
		return status;
	}
	do {
		status = VL53L8CX_RdMulti(&(p_dev->platform), VL53L8CX_UI_CMD_STATUS,
				p_dev->temp_buffer, 4);
		status |= VL53L8CX_WaitMs(&(p_dev->platform), 10);
		if(status != VL53L8CX_STATUS_OK)
		{
			return status;
		}
		if(p_dev->temp_buffer[2] >= (uint8_t)0x7f)
		{
			return VL53L8CX_MCU_ERROR;
		}
		if(timeout++ >= (uint8_t)200)
		{
			return VL53L8CX_STATUS_TIMEOUT_ERROR;
		}
	}while (p_dev->temp_buffer[1] != 0x03);

	return status;
}

static uint8_t _vl53l8cx_program_output_config(
		VL53L8CX_Configuration 		 *p_dev)
{
	uint8_t resolution, status = VL53L8CX_STATUS_OK;
	uint32_t i;
	uint32_t header_config[2] = {0, 0};
	union Block_header bh;

	status = vl53l8cx_get_resolution(p_dev, &resolution);
	if(status != VL53L8CX_STATUS_OK)
	{
		return status;
	}
	if(resolution != VL53L8CX_RESOLUTION_8X8)
	{
		return VL53L8CX_STATUS_ERROR;
	}
	p_dev->data_read_size = 0;

	/* Enable mandatory output (meta and common data) */
	uint32_t output_bh_enable[] = {
			0x0001FFFFU,
			0x00000000U,
			0x00000000U,
			0xC0000000U};

	/* Send addresses of possible output */
	uint32_t output[] ={
			0x0000000DU,
			0x54000040U,
			0x9FD800C0U,
			0x9FE40140U,
			0x9FF80040U,
			0x9FFC0404U,
			0xA0FC0100U,
			0xA10C0100U,
			0xA11C00C0U,
			0xA1280902U,
			0xA2480040U,
			0xA24C0081U,
			0xA2540081U,
			0xA25C0081U,
			0xA2640081U,
			0xA26C0084U,
			0xA28C0082U};

	/* Update data size */
	for (i = 0; i < (uint32_t)(sizeof(output)/sizeof(uint32_t)); i++)
	{
		if ((output[i] == (uint8_t)0) 
                    || ((output_bh_enable[i/(uint32_t)32]
                         &((uint32_t)1 << (i%(uint32_t)32))) == (uint32_t)0))
		{
			continue;
		}

		bh.bytes = output[i];
		if (((uint8_t)bh.type >= (uint8_t)0x1) 
                    && ((uint8_t)bh.type < (uint8_t)0x0d))
		{
			if ((bh.idx >= (uint16_t)0x54d0) 
                            && (bh.idx < (uint16_t)(0x54d0 + 960)))
			{
				bh.size = resolution;
			}	
			else 
			{
				bh.size = (uint16_t)resolution * p_dev->platform.target_slots;
			}
			output[i] = bh.bytes;
			p_dev->data_read_size += bh.type * bh.size;
		}
		else
		{
			p_dev->data_read_size += bh.size;
		}

		p_dev->data_read_size += (uint32_t)4;
	}
	p_dev->data_read_size += (uint32_t)24;

	status |= vl53l8cx_dci_write_data(p_dev,
			(uint8_t*)&(output), 
                        VL53L8CX_DCI_OUTPUT_LIST, (uint16_t)sizeof(output));
        
	if(status != VL53L8CX_STATUS_OK)
	{
		return status;
	}
	header_config[0] = p_dev->data_read_size;
	header_config[1] = i + (uint32_t)1;

	status |= vl53l8cx_dci_write_data(p_dev, (uint8_t*)&(header_config),
			VL53L8CX_DCI_OUTPUT_CONFIG,
                        (uint16_t)sizeof(header_config));
	if(status != VL53L8CX_STATUS_OK)
	{
		return status;
	}
	status |= vl53l8cx_dci_write_data(p_dev, (uint8_t*)&(output_bh_enable),
			VL53L8CX_DCI_OUTPUT_ENABLES,
                        (uint16_t)sizeof(output_bh_enable));

	return status;
}

static uint8_t _vl53l8cx_read_xtalk(
		VL53L8CX_Configuration		*p_dev,
		uint8_t				*p_xtalk_data)
{
	uint8_t status;
	uint8_t footer[] = {0x00, 0x00, 0x00, 0x0F, 0x00, 0x01, 0x03, 0x04};

	status = _vl53l8cx_write_command(p_dev, 0x2fb8,
			VL53L8CX_GET_XTALK_CMD, sizeof(VL53L8CX_GET_XTALK_CMD));
	if(status != VL53L8CX_STATUS_OK)
	{
		return status;
	}
	status = VL53L8CX_RdMulti(&(p_dev->platform), VL53L8CX_UI_CMD_START,
			p_dev->temp_buffer, VL53L8CX_XTALK_BUFFER_SIZE + (uint16_t)4);
	if(status != VL53L8CX_STATUS_OK)
	{
		return status;
	}

	(void)memcpy(p_xtalk_data, &(p_dev->temp_buffer[8]),
			VL53L8CX_XTALK_BUFFER_SIZE - sizeof(footer));
	(void)memcpy(&p_xtalk_data[VL53L8CX_XTALK_BUFFER_SIZE - sizeof(footer)],
			footer, sizeof(footer));
	return vl53l8cx_valid_xtalk(p_xtalk_data) ? VL53L8CX_STATUS_OK
			: VL53L8CX_STATUS_CORRUPTED_FRAME;
}

uint8_t vl53l8cx_calibrate_xtalk(
		VL53L8CX_Configuration		*p_dev,
		uint16_t			reflectance_percent,
		uint8_t				nb_samples,
		uint16_t			distance_mm)
{
	uint16_t timeout = 0;
	uint8_t cmd[] = {0x00, 0x03, 0x00, 0x00};
	uint8_t status, resolution;
	uint8_t parameters[5];
	int io_error;

	if((reflectance_percent < 1) || (reflectance_percent > 99)
		|| (distance_mm < 600) || (distance_mm > 3000)
		|| (nb_samples < 1) || (nb_samples > 16))
	{
		return VL53L8CX_STATUS_INVALID_PARAM;
	}

	status = vl53l8cx_get_resolution(p_dev, &resolution);
	if(status != VL53L8CX_STATUS_OK)
	{
		return status;
	}
	status = vl53l8cx_set_resolution(p_dev, VL53L8CX_RESOLUTION_8X8);
	if(status != VL53L8CX_STATUS_OK)
	{
		return status;
	}

	/* Send Xtalk calibration buffer */
	status = _vl53l8cx_write_command(p_dev, 0x2c28,
			VL53L8CX_CALIBRATE_XTALK, sizeof(VL53L8CX_CALIBRATE_XTALK));
	if(status != VL53L8CX_STATUS_OK)
	{
		return status;
	}
	status = vl53l8cx_reset_pipeline(p_dev);
	if(status != VL53L8CX_STATUS_OK)
	{
		return status;
	}

	/* Format all three fields in the same DCI block. */
	reflectance_percent *= 16;
	distance_mm *= 4;
	(void)memcpy(parameters, &distance_mm, 2);
	(void)memcpy(parameters + 2, &reflectance_percent, 2);
	parameters[4] = nb_samples;
	status = vl53l8cx_dci_replace_data(p_dev, p_dev->temp_buffer,
			VL53L8CX_DCI_CAL_CFG, 8, parameters, sizeof(parameters), 0);
	if(status != VL53L8CX_STATUS_OK)
	{
		return status;
	}
	status = _vl53l8cx_program_output_config(p_dev);
	if(status != VL53L8CX_STATUS_OK)
	{
		return status;
	}

	/* Start ranging session */
	status = _vl53l8cx_write_command(p_dev, VL53L8CX_UI_CMD_END - 3,
			cmd, sizeof(cmd));
	if(status != VL53L8CX_STATUS_OK)
	{
		goto stop;
	}

	/* Wait for end of calibration */
	for(;;)
	{
		status = VL53L8CX_RdMulti(&(p_dev->platform), 0x0, p_dev->temp_buffer, 4);
		if(status != VL53L8CX_STATUS_OK)
		{
			goto stop;
		}
		if(p_dev->temp_buffer[0] != VL53L8CX_STATUS_ERROR)
		{
			if((p_dev->temp_buffer[2] >= 0x7f) && (p_dev->temp_buffer[3] & 0x80))
			{
				return VL53L8CX_STATUS_XTALK_FAILED;
			}
			break;
		}
		if(timeout++ >= (uint16_t)400)
		{
			status = VL53L8CX_STATUS_TIMEOUT_ERROR;
			goto stop;
		}
		status = VL53L8CX_WaitMs(&(p_dev->platform), 50);
		if(status != VL53L8CX_STATUS_OK)
		{
			goto stop;
		}
	}

	status = _vl53l8cx_read_xtalk(p_dev, p_dev->xtalk_data);
	if(status != VL53L8CX_STATUS_OK)
	{
		return status;
	}

	/* Reset default buffer. The session applies all ranging settings at start. */
	status = _vl53l8cx_write_command(p_dev, 0x2c34,
			p_dev->default_configuration, VL53L8CX_CONFIGURATION_SIZE);
	if(status != VL53L8CX_STATUS_OK)
	{
		return status;
	}
	status = vl53l8cx_reset_pipeline(p_dev);
	if(status != VL53L8CX_STATUS_OK)
	{
		return status;
	}
	return vl53l8cx_set_resolution(p_dev, resolution);

stop:
	/* The command may be running. Preserve the original error during cleanup. */
	io_error = p_dev->platform.io_error;
	(void)vl53l8cx_stop_ranging(p_dev);
	p_dev->platform.io_error = io_error;
	return status;
}

uint8_t vl53l8cx_get_caldata_xtalk(
		VL53L8CX_Configuration		*p_dev,
		uint8_t				*p_xtalk_data)
{
	uint8_t status, resolution;

	status = vl53l8cx_get_resolution(p_dev, &resolution);
	if(status != VL53L8CX_STATUS_OK)
	{
		return status;
	}
	status = vl53l8cx_set_resolution(p_dev, VL53L8CX_RESOLUTION_8X8);
	if(status != VL53L8CX_STATUS_OK)
	{
		return status;
	}
	status = _vl53l8cx_read_xtalk(p_dev, p_xtalk_data);
	if(status != VL53L8CX_STATUS_OK)
	{
		return status;
	}
	return vl53l8cx_set_resolution(p_dev, resolution);
}

uint8_t vl53l8cx_set_caldata_xtalk(
		VL53L8CX_Configuration		*p_dev,
		uint8_t				*p_xtalk_data)
{
	uint8_t resolution, status;

	status = vl53l8cx_get_resolution(p_dev, &resolution);
	if(status != VL53L8CX_STATUS_OK)
	{
		return status;
	}
	(void)memcpy(p_dev->xtalk_data, p_xtalk_data, VL53L8CX_XTALK_BUFFER_SIZE);
	return vl53l8cx_set_resolution(p_dev, resolution);
}

uint8_t vl53l8cx_get_xtalk_margin(
		VL53L8CX_Configuration		*p_dev,
		uint32_t			*p_xtalk_margin)
{
	uint8_t status = VL53L8CX_STATUS_OK;

	status |= vl53l8cx_dci_read_data(p_dev, (uint8_t*)p_dev->temp_buffer,
			VL53L8CX_DCI_XTALK_CFG, 16);

	(void)memcpy(p_xtalk_margin, p_dev->temp_buffer, 4);
	*p_xtalk_margin = *p_xtalk_margin/(uint32_t)2048;

	return status;
}

uint8_t vl53l8cx_set_xtalk_margin(
		VL53L8CX_Configuration		*p_dev,
		uint32_t			xtalk_margin)
{
	uint8_t status = VL53L8CX_STATUS_OK;
        uint32_t margin_kcps = xtalk_margin;

	if(margin_kcps > (uint32_t)10000)
	{
		status |= VL53L8CX_STATUS_INVALID_PARAM;
	}
	else
	{
		margin_kcps = margin_kcps*(uint32_t)2048;
		status |= vl53l8cx_dci_replace_data(p_dev, p_dev->temp_buffer,
				VL53L8CX_DCI_XTALK_CFG, 16,
                                (uint8_t*)&margin_kcps, 4, 0x00);
	}

	return status;
}
