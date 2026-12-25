/** @file wnet_iface_u.c
* Unices-specific implementation of Waola network interface wrapper.
*/

#include "pch.h"

#include "warper_u.h"

#include "wnet_iface.h"

int wnet_iface_prepare_for_arp(wnet_iface_t* self)
{
	warper_t* warper = wnet_iface_get_arper(self);
	int rc = warper_setup_communication_device(warper, self);

#if defined(__APPLE__)
	if (0 == rc && warper_is_mac_addr_hidden(wnet_iface_get_mac_addr(self))) {
		byte mac_addr[ETHER_ADDR_LEN];
		rc = warper_reveal_mac_addr(warper, wnet_iface_get_name(self), mac_addr);

		if (0 == rc) {
			wnet_iface_set_mac_addr(self, mac_addr);
			wlog_if_level(wll_verbose, "%s: got MAC address hidden by macOS through BPF\n",
				wnet_iface_get_name(self));
		}
	}
#endif

	if (0 == rc) {
		warper_prepare_req_buffer(warper, self);
	}
	else {
		wlog_if_level(wll_warning, "Setup communication device failed\n");
	}

	return rc;
}
