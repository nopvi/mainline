// SPDX-License-Identifier: GPL-2.0-only
/*
 * Early boot framebuffer probe for boards without a serial console.
 *
 * Fills candidate framebuffer addresses with solid colours during early init
 * and white during late init, so the screen shows how far the kernel got and
 * which buffer the display controller is scanning out.
 */
#include <linux/init.h>
#include <linux/io.h>

#define FB_SIZE   0x00c00000UL

static void panicate_paint(unsigned long phys, u32 colour)
{
	void __iomem *fb;
	unsigned long i;

	fb = ioremap(phys, FB_SIZE);
	if (!fb)
		return;
	for (i = 0; i < FB_SIZE; i += 4)
		writel(colour, fb + i);
	iounmap(fb);
}

static int __init panicate_early(void)
{
	panicate_paint(0x9d000000UL, 0xffff0000);	/* red   */
	panicate_paint(0x9e000000UL, 0xff00ff00);	/* green */
	panicate_paint(0x9c000000UL, 0xff0000ff);	/* blue  */
	return 0;
}
early_initcall(panicate_early);

static int __init panicate_late(void)
{
	panicate_paint(0x9d000000UL, 0xffffffff);	/* white */
	panicate_paint(0x9e000000UL, 0xffffffff);
	panicate_paint(0x9c000000UL, 0xffffffff);
	return 0;
}
late_initcall(panicate_late);
