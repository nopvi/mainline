// SPDX-License-Identifier: GPL-2.0
/*
 * Spreadtrum USB analog pinmux driver.
 *
 * Configures the USB data line mux through a syscon register and enables the
 * mux supply. The mux value can be changed through sysfs.
 */

#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>

struct sprd_usbmux {
	struct regmap *regmap;
	u32 reg;
	u32 mask;
	u32 mux;
	struct regulator *vdd;
};

static ssize_t mux_show(struct device *dev, struct device_attribute *a, char *buf)
{
	struct sprd_usbmux *m = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", m->mux);
}

static ssize_t mux_store(struct device *dev, struct device_attribute *a,
			 const char *buf, size_t count)
{
	struct sprd_usbmux *m = dev_get_drvdata(dev);
	unsigned int val;
	int ret;

	ret = kstrtouint(buf, 0, &val);
	if (ret)
		return ret;
	if (val & ~m->mask)
		return -EINVAL;

	m->mux = val;
	ret = regmap_update_bits(m->regmap, m->reg, m->mask, val);
	if (ret)
		return ret;

	dev_info(dev, "usb mux set to 0x%x (reg 0x%x mask 0x%x)\n",
		 val, m->reg, m->mask);
	return count;
}

static DEVICE_ATTR_RW(mux);

static int sprd_usbpinmux_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct sprd_usbmux *m;
	struct of_phandle_args args;
	u32 val;
	int ret;

	m = devm_kzalloc(dev, sizeof(*m), GFP_KERNEL);
	if (!m)
		return -ENOMEM;

	ret = of_parse_phandle_with_fixed_args(dev->of_node, "usb-mux-syscon",
					       2, 0, &args);
	if (ret) {
		dev_err(dev, "missing usb-mux-syscon\n");
		return ret;
	}
	m->regmap = syscon_node_to_regmap(args.np);
	of_node_put(args.np);
	if (IS_ERR(m->regmap))
		return PTR_ERR(m->regmap);
	m->reg = args.args[0];
	m->mask = args.args[1];

	if (!of_property_read_u32(dev->of_node, "sprd,mux-value", &val))
		m->mux = val & m->mask;
	else
		m->mux = 1;

	m->vdd = devm_regulator_get_optional(dev, "vdd");
	if (IS_ERR(m->vdd))
		m->vdd = NULL;
	if (m->vdd) {
		if (!of_property_read_u32(dev->of_node, "sprd,vdd-voltage", &val))
			regulator_set_voltage(m->vdd, val, val);
		ret = regulator_enable(m->vdd);
		if (ret)
			dev_warn(dev, "failed to enable vdd: %d\n", ret);
	}

	ret = regmap_update_bits(m->regmap, m->reg, m->mask, m->mux);
	if (ret)
		dev_err(dev, "failed to set usb mux\n");

	dev_set_drvdata(dev, m);
	device_create_file(dev, &dev_attr_mux);
	dev_info(dev, "usbpinmux ready: reg 0x%x mask 0x%x mux 0x%x\n",
		 m->reg, m->mask, m->mux);
	return 0;
}

static const struct of_device_id sprd_usbpinmux_of_match[] = {
	{ .compatible = "sprd,ums9230-usbpinmux" },
	{ }
};
MODULE_DEVICE_TABLE(of, sprd_usbpinmux_of_match);

static struct platform_driver sprd_usbpinmux_driver = {
	.probe = sprd_usbpinmux_probe,
	.driver = {
		.name = "sprd-usbpinmux",
		.of_match_table = sprd_usbpinmux_of_match,
	},
};
module_platform_driver(sprd_usbpinmux_driver);
MODULE_DESCRIPTION("Spreadtrum USB analog pinmux");
MODULE_LICENSE("GPL");
