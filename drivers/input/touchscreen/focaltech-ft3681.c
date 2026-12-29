// SPDX-License-Identifier: GPL-2.0-only
/*
 * FocalTech FT3681 touchscreen driver.
 *
 * Powers up the controller, reads the boot ID and logs the chip, firmware
 * and vendor registers. Input device registration is not implemented yet.
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>

#define FT_CMD_START1		0x55
#define FT_CMD_START2		0xAA
#define FT_CMD_START_DELAY_MS	12
#define FT_CMD_READ_ID		0x90
#define FT_CMD_READ_ID_LEN	4

#define FT_REG_CHIP_ID		0xA3
#define FT_REG_FW_VER		0xA6
#define FT_REG_VENDOR_ID	0xA8

#define FT3681_ID_H		0x36
#define FT3681_ID_L		0x81

struct ft3681 {
	struct i2c_client *client;
	struct regulator *vdd;
	struct regulator *vcc_i2c;
	struct gpio_desc *reset_gpio;
	struct gpio_desc *avdd_gpio;
	bool skip_reset;
};

static int ft3681_write(struct ft3681 *ts, const u8 *buf, int len)
{
	struct i2c_msg msg = {
		.addr = ts->client->addr,
		.flags = 0,
		.len = len,
		.buf = (u8 *)buf,
	};

	return i2c_transfer(ts->client->adapter, &msg, 1) == 1 ? 0 : -EIO;
}

/* Write a command and read back the response. */
static int ft3681_write_then_read(struct ft3681 *ts, const u8 *cmd, int clen,
				  u8 *rbuf, int rlen)
{
	struct i2c_msg msgs[2] = {
		{ .addr = ts->client->addr, .flags = 0,     .len = clen, .buf = (u8 *)cmd },
		{ .addr = ts->client->addr, .flags = I2C_M_RD, .len = rlen, .buf = rbuf },
	};
	int ret = i2c_transfer(ts->client->adapter, msgs, 2);

	return ret == 2 ? 0 : (ret < 0 ? ret : -EIO);
}

static int ft3681_read_reg(struct ft3681 *ts, u8 reg, u8 *val)
{
	return ft3681_write_then_read(ts, &reg, 1, val, 1);
}

static int ft3681_power_on(struct ft3681 *ts)
{
	int ret;

	/*
	 * With "focaltech,skip-reset" the controller is left in the state the
	 * bootloader handed over, since this driver does not upload firmware.
	 */
	if (ts->avdd_gpio)
		gpiod_set_value_cansleep(ts->avdd_gpio, 1);
	if (!ts->skip_reset)
		gpiod_set_value_cansleep(ts->reset_gpio, 0);
	usleep_range(1000, 2000);

	ret = regulator_enable(ts->vdd);
	if (ret)
		return ret;

	if (ts->vcc_i2c) {
		ret = regulator_enable(ts->vcc_i2c);
		if (ret)
			goto err_vdd;
	}

	if (!ts->skip_reset) {
		gpiod_set_value_cansleep(ts->reset_gpio, 1);
		msleep(200);
	}

	return 0;

err_vdd:
	regulator_disable(ts->vdd);
	return ret;
}

static void ft3681_power_off(struct ft3681 *ts)
{
	gpiod_set_value_cansleep(ts->reset_gpio, 0);
	usleep_range(1000, 2000);
	if (ts->vcc_i2c)
		regulator_disable(ts->vcc_i2c);
	regulator_disable(ts->vdd);
}

/* Dump the standard FocalTech identification registers. */
static void ft3681_probe_dump(struct ft3681 *ts)
{
	const u8 start[2] = { FT_CMD_START1, FT_CMD_START2 };
	static const u8 regs[] = { FT_REG_CHIP_ID, FT_REG_FW_VER, FT_REG_VENDOR_ID };
	int i, ret;
	u8 v = 0;

	ret = ft3681_write(ts, start, sizeof(start));
	dev_info(&ts->client->dev, "start command: ret=%d\n", ret);

	for (i = 0; i < (int)ARRAY_SIZE(regs); i++) {
		u8 cmd = regs[i];

		v = 0;
		ret = ft3681_write_then_read(ts, &cmd, 1, &v, 1);
		dev_info(&ts->client->dev, "reg %#x: ret=%d val=%#x\n",
			 regs[i], ret, v);
	}
}

static int ft3681_read_boot_id(struct ft3681 *ts, u8 *id_h, u8 *id_l)
{
	const u8 start[2] = { FT_CMD_START1, FT_CMD_START2 };
	const u8 cmd[FT_CMD_READ_ID_LEN] = { FT_CMD_READ_ID, 0x00, 0x00, 0x00 };
	u8 id[2] = { 0 };
	int ret;

	ret = ft3681_write(ts, start, sizeof(start));
	if (ret) {
		dev_info(&ts->client->dev, "start command failed: %d\n", ret);
		return ret;
	}

	msleep(FT_CMD_START_DELAY_MS);

	ret = ft3681_write_then_read(ts, cmd, sizeof(cmd), id, sizeof(id));
	if (ret) {
		dev_info(&ts->client->dev, "id read failed: %d\n", ret);
		return ret;
	}

	if (!id[0] || !id[1])
		return -ENODEV;

	*id_h = id[0];
	*id_l = id[1];
	return 0;
}

static int ft3681_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct ft3681 *ts;
	u8 id_h = 0, id_l = 0, reg = 0;
	int ret;

	ts = devm_kzalloc(dev, sizeof(*ts), GFP_KERNEL);
	if (!ts)
		return -ENOMEM;

	ts->client = client;
	i2c_set_clientdata(client, ts);

	ts->avdd_gpio = devm_gpiod_get_optional(dev, "avdd", GPIOD_OUT_HIGH);
	if (IS_ERR(ts->avdd_gpio))
		return dev_err_probe(dev, PTR_ERR(ts->avdd_gpio), "avdd-gpios\n");

	ts->skip_reset = of_property_read_bool(dev->of_node, "focaltech,skip-reset");
	ts->reset_gpio = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(ts->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(ts->reset_gpio), "reset-gpios\n");
	if (!ts->reset_gpio)
		return dev_err_probe(dev, -EINVAL, "missing reset-gpios\n");

	ts->vdd = devm_regulator_get(dev, "vdd");
	if (IS_ERR(ts->vdd))
		return dev_err_probe(dev, PTR_ERR(ts->vdd), "vdd supply\n");

	ts->vcc_i2c = devm_regulator_get_optional(dev, "vcc-i2c");
	if (IS_ERR(ts->vcc_i2c)) {
		if (PTR_ERR(ts->vcc_i2c) != -ENODEV)
			return dev_err_probe(dev, PTR_ERR(ts->vcc_i2c), "vcc-i2c supply\n");
		ts->vcc_i2c = NULL;
	}

	ret = ft3681_power_on(ts);
	if (ret)
		return dev_err_probe(dev, ret, "power on failed\n");

	ft3681_probe_dump(ts);
	ret = ft3681_read_boot_id(ts, &id_h, &id_l);
	if (ret) {
		dev_err(dev, "failed to read boot id: %d\n", ret);
		goto out_off;
	}

	if (id_h == FT3681_ID_H && id_l == FT3681_ID_L)
		dev_info(dev, "boot id 0x%02x 0x%02x (FT3681)\n",
			 id_h, id_l);
	else
		dev_warn(dev, "boot id 0x%02x 0x%02x, expected FT3681 (0x36 0x81)\n",
			 id_h, id_l);

	if (!ft3681_read_reg(ts, FT_REG_CHIP_ID, &reg))
		dev_info(dev, "chip id reg 0x%02x = 0x%02x\n", FT_REG_CHIP_ID, reg);
	if (!ft3681_read_reg(ts, FT_REG_FW_VER, &reg))
		dev_info(dev, "firmware version 0x%02x\n", reg);
	if (!ft3681_read_reg(ts, FT_REG_VENDOR_ID, &reg))
		dev_info(dev, "vendor id 0x%02x\n", reg);

	/* Input device registration is left for a follow-up. */
	dev_info(dev, "probe complete\n");
	return 0;

out_off:
	ft3681_power_off(ts);
	return ret;
}

static void ft3681_remove(struct i2c_client *client)
{
	ft3681_power_off(i2c_get_clientdata(client));
}

static const struct of_device_id ft3681_of_match[] = {
	{ .compatible = "focaltech,ft3681" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, ft3681_of_match);

static const struct i2c_device_id ft3681_i2c_id[] = {
	{ "ft3681" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, ft3681_i2c_id);

static struct i2c_driver ft3681_driver = {
	.driver = {
		.name = "focaltech-ft3681",
		.of_match_table = ft3681_of_match,
	},
	.probe = ft3681_probe,
	.remove = ft3681_remove,
	.id_table = ft3681_i2c_id,
};
module_i2c_driver(ft3681_driver);

MODULE_DESCRIPTION("FocalTech FT3681 touchscreen driver");
MODULE_LICENSE("GPL");
