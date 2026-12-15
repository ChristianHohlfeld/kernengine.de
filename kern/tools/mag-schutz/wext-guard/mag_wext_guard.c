// SPDX-License-Identifier: GPL-2.0
/*
 * mag_wext_guard: takes a driver's own "wireless extensions" handlers off its network devices.
 *
 * Why (docs/lehrer-mag.md, "Schutz"; mag, 11. and 12.12.2026): mag's WLAN stick runs the vendor
 * driver aic8800_fdrv as an access point. Its wext handlers (aicwf_get_name,
 * aicwf_get_wireless_stats) read rwnx_vif->sta.ap, a union member that is only a pointer on a
 * station; on an access point it holds something else, and the kernel dies in the handler - while
 * it holds the network lock (rtnl). The dead task never gives it back: from then on everything that
 * asks the kernel about its network devices hangs for good (systemd-networkd, every new ssh login,
 * DNS, the gateways) until the machine is reset. Any program can set it off: a Chromium that starts
 * (ioctl SIOCGIWNAME), a read of /proc/net/wireless.
 *
 * What it does: for every network device whose wireless_handlers lie in that driver's module, it
 * sets them to NULL - at load for the devices that are there, and at every later event of a device
 * (a stick plugged in again registers a new one). The kernel then answers wext itself, through
 * cfg80211's handlers (CONFIG_CFG80211_WEXT), which know an access point from a station. The
 * driver's nl80211 side (hostapd, iw) is not touched.
 *
 * Both the handlers' callers (wext ioctl, /proc/net/wireless) and the notifier run under rtnl: the
 * pointer never changes under a reader.
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/netdevice.h>
#include <linux/rtnetlink.h>
#include <linux/kallsyms.h>
#include <linux/string.h>
#include <net/iw_handler.h>

static char *treiber = "aic8800_fdrv";
module_param(treiber, charp, 0444);
MODULE_PARM_DESC(treiber, "module whose wext handlers are taken off its network devices");

static unsigned int entschaerft;
module_param(entschaerft, uint, 0444);
MODULE_PARM_DESC(entschaerft, "how many network devices lost the driver's wext handlers (read only)");

#ifdef CONFIG_WIRELESS_EXT
/* Is this address inside the module named by "treiber"? (sprint_symbol: "name+0x0/0x40 [module]") */
static bool im_treiber(const void *address)
{
	char symbol[KSYM_SYMBOL_LEN];
	char tag[MODULE_NAME_LEN + 3];

	sprint_symbol(symbol, (unsigned long)address);
	snprintf(tag, sizeof(tag), "[%s]", treiber);
	return strstr(symbol, tag) != NULL;
}
#endif

static void entschaerfen(struct net_device *dev)
{
#ifdef CONFIG_WIRELESS_EXT
	const struct iw_handler_def *handlers;

	ASSERT_RTNL();
	handlers = dev->wireless_handlers;
	if (!handlers || !im_treiber(handlers))
		return;
	dev->wireless_handlers = NULL;
	entschaerft++;
	pr_warn("mag_wext_guard: %s: wext handlers of %s (%pS) taken off; cfg80211 answers wext now\n",
		dev->name, treiber, handlers);
#endif
}

static int ereignis(struct notifier_block *nb, unsigned long event, void *ptr)
{
	entschaerfen(netdev_notifier_info_to_dev(ptr));
	return NOTIFY_DONE;
}

static struct notifier_block melder = { .notifier_call = ereignis };

static int __init guard_init(void)
{
	int err;

	/* Registering replays NETDEV_REGISTER for every device that exists, under rtnl. */
	err = register_netdevice_notifier(&melder);
	if (err)
		return err;
	pr_info("mag_wext_guard: watching the network devices of %s (%u made safe at load)\n",
		treiber, entschaerft);
	return 0;
}

static void __exit guard_exit(void)
{
	unregister_netdevice_notifier(&melder);
	pr_info("mag_wext_guard: unloaded; devices made safe stay safe, new ones are not watched\n");
}

module_init(guard_init);
module_exit(guard_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("mag: take a driver's crashing wireless-extensions handlers off its network devices");
MODULE_VERSION("1.0.0");
