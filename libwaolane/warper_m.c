/** @file warper_m.c
* macOS- and FreeBSD-specific (BPF-based) implementation of Waola ARP client.
*/

#include "pch.h"

#include "warper_m.h"

int warper_setup_communication_device(warper_t* self, const wnet_iface_t* const nif)
{
	int rc = ENOMEM;
	
	const char* ifname = wnet_iface_get_name(nif);

	for (int i = 0; 0 != rc && i < WDEF_TRY_COUNT; ++i) {
		rc = do_setup_communication_device(self, ifname);

		if (0 != rc) {
			wlog_if_level(wll_debug, "Couldn't setup communication device, will wait for %u ms\n",
				WDEF_WAIT_TIME_MS << i);
			wthread_sleep(WDEF_WAIT_TIME_MS << i);
		}
	}

#if defined(__APPLE__)
	if (EACCES == rc) {
		wlog_if_level(wll_warning, "%s: no permission to open /dev/bpf* devices, which are necessary for network scanning.\n"
			"Run Waola with sudo or adjust the permissions with macOsBpf/install_daemon.sh, see README.md\n",
			ifname);
	}
#endif

	return rc;
}

static struct bpf_insn arp_reply_insn[] = {
	// Load word at octet 12
	BPF_STMT(BPF_LD | BPF_H | BPF_ABS, 12),
	// If not ETHERTYPE_ARP, skip next 3 (and return nothing)
	BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, ETHERTYPE_ARP, 0, 3),
	// Load word at octet 20
	BPF_STMT(BPF_LD | BPF_H | BPF_ABS, 20),
	// If not ARPOP_REPLY, skip next 1 (and return nothing)
	BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, ARPOP_REPLY, 0, 1),
	// Valid ARP reply received, return message
	BPF_STMT(BPF_RET | BPF_K, ARPPCKTSIZ),
	// Return nothing
	BPF_STMT(BPF_RET | BPF_K, 0),
};

static const struct bpf_program arp_reply_filter = {
	sizeof arp_reply_insn / sizeof(arp_reply_insn[0]),
	arp_reply_insn
};

static int do_setup_communication_device(warper_t* self, const char* const ifname)
{
	int rc = 0;
	
	int fd = -1;
	char device[] = "/dev/bpf000";

	for (int i = 0; i < 1000; ++i)
	{
		snprintf(device, sizeof(device), "/dev/bpf%d", i);

		fd = open(device, O_RDWR);

		if (fd < 0 && EBUSY == errno)
		{
			continue;
		}
		else
		{
			break;
		}
	}

	if (fd < 0)
	{
		rc = errno;	
		wlog_if_level(EACCES != rc ? wll_error : wll_debug,
			"%s: unable to open any bpf device: %s (%d)\n",
			__func__, strerror(rc), rc);
		goto end;
	}

	wlog_if_level(wll_debug, "%s: successfully opened %s\n",
		__func__, device);

	struct ifreq ifreq;
	strncpy(ifreq.ifr_name, ifname, IFNAMSIZ);

	if (ioctl(fd, BIOCSETIF, &ifreq) == -1) {
		rc = errno;	
		wlog_if_level(wll_error, "%s BIOCSETIF failed: %s (%d)\n",
			device, strerror(rc), rc);
		close(fd);
		goto end;
	}

	if (ioctl(fd, BIOCSETF, &arp_reply_filter) == -1) {
		rc = errno;	
		wlog_if_level(wll_error, "%s BIOCSETF failed: %s (%d)\n",
			device, strerror(rc), rc);
		close(fd);
		goto end;
	}

	uint32_t yes = 1;

	if (ioctl(fd, BIOCIMMEDIATE, &yes) == -1) {
		rc = errno;	
		wlog_if_level(wll_error, "%s BIOCIMMEDIATE failed: %s (%d)\n",
			device, strerror(rc), rc);
		close(fd);
		goto end;
	}

	u_int buf_size;
	
	if (ioctl(fd, BIOCGBLEN, &buf_size) == -1) {
		rc = errno;	
		wlog_if_level(wll_error, "%s BIOCGBLEN failed: %s (%d)\n",
			device, strerror(rc), rc);
		close(fd);
		goto end;
	}
	
	warper_set_file_descriptor(self, fd);
	warper_set_buf_size(self, buf_size);
	
	wlog_if_level(wll_debug, "%s: successfully set up %s\n",
		__func__, device);

end:
	if (0 != rc) {
		warper_set_errno(self, rc);
	}

	return rc;
}

#if defined(__APPLE__)
/*
Since macOS 27 the system may tell a program that the MAC address of every network
interface is 02:00:00:00:00:00. Programs run by root get the real addresses. For
the others Apple offers com.apple.developer.networking.topology-observation
entitlement, but it requires a provisioning profile and thus a membership in Apple
Developer Program, so not every build of Waola can have it.

IOKit and SystemConfiguration still return a MAC address, but for Wi-Fi it is
the hardware one rather than the private one which is really used on the network.

BPF, which is necessary for scanning anyway, knows the right one: network interface
fills in the source address of a frame being sent (see BIOCSHDRCMPLT in `man bpf`),
and BPF returns locally sent frames too (see BIOCSSEESENT). So send a single frame
with EtherType reserved for local experiments and look at its source address.
*/
#define ETHERTYPE_LOCAL_EXPERIMENT 0x88B5
#define PROBE_FRAME_SIZE (ETHER_MIN_LEN - ETHER_CRC_LEN)
#define PROBE_TAG_SIZE 16

BOOL warper_is_mac_addr_hidden(const byte* const mac_addr)
{
	static const byte placeholder[ETHER_ADDR_LEN] = { 0x02 };
	return memcmp(mac_addr, placeholder, ETHER_ADDR_LEN) == 0;
}

int warper_reveal_mac_addr(warper_t* self, const char* const ifname,
	byte* const mac_addr)
{
	int fd = warper_get_file_descriptor(self);
	int rc = do_reveal_mac_addr(fd, warper_get_buf_size(self), mac_addr);

	if (0 == rc && ioctl(fd, BIOCSETF, &arp_reply_filter) == -1) {
		rc = errno;
	}

	if (0 != rc) {
		wlog_if_level(wll_error, "%s: macOS hides the MAC address of this network interface, "
			"and Waola was unable to find it out by itself: %s (%d).\n"
			"Other hosts can't answer without it, so this interface will not be scanned.\n"
			"Try to run Waola with sudo or see 'Hidden MAC addresses' in README.md\n",
			ifname, strerror(rc), rc);
		close(fd);
		warper_set_file_descriptor(self, -1);
		rc = EPERM;
		warper_set_errno(self, rc);
	}

	return rc;
}

static int do_reveal_mac_addr(int fd, size_t buf_size, byte* const mac_addr)
{
	static struct bpf_insn probe_insn[] = {
		// Load word at octet 12
		BPF_STMT(BPF_LD | BPF_H | BPF_ABS, 12),
		// If not ETHERTYPE_LOCAL_EXPERIMENT, skip next 1 (and return nothing)
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, ETHERTYPE_LOCAL_EXPERIMENT, 0, 1),
		// Return the frame
		BPF_STMT(BPF_RET | BPF_K, PROBE_FRAME_SIZE),
		// Return nothing
		BPF_STMT(BPF_RET | BPF_K, 0),
	};

	static const struct bpf_program probe_filter = {
		sizeof probe_insn / sizeof(probe_insn[0]),
		probe_insn
	};

	static const struct timeval timeout = {
		.tv_sec = ARP_TIMEOUT_S,
		.tv_usec = ARP_TIMEOUT_MS * 1000
	};

	int rc = 0;

	byte* buffer = walloc_s(buf_size);

	if (!buffer) {
		rc = ENOMEM;
		goto end;
	}

	if (ioctl(fd, BIOCSETF, &probe_filter) == -1
		|| ioctl(fd, BIOCSRTIMEOUT, &timeout) == -1) {
		rc = errno;
		goto cleanup;
	}

	byte frame[PROBE_FRAME_SIZE] = { 0 };
	struct ether_header* const ether_header = (struct ether_header*)frame;
	byte* const tag = frame + sizeof(struct ether_header);

	memset(ether_header->ether_dhost, 0xff, ETHER_ADDR_LEN);
	ether_header->ether_type = htons(ETHERTYPE_LOCAL_EXPERIMENT);
	// Distinguishes the frame from the same ones sent by other hosts
	arc4random_buf(tag, PROBE_TAG_SIZE);

	for (int i = 0; i < ARP_REQ_TRY_COUNT; ++i) {
		if (write(fd, frame, sizeof(frame)) != sizeof(frame)) {
			rc = errno;
			continue;
		}

		ssize_t resp_len = read(fd, buffer, buf_size);

		if (resp_len < 0) {
			rc = errno;
			continue;
		}

		rc = ETIMEDOUT;
		const byte* ptr = buffer;

		while (resp_len >= (ssize_t)sizeof(struct bpf_hdr)) {
			const struct bpf_hdr* bpf_hdr = (const struct bpf_hdr*)ptr;
			const ssize_t record_size = BPF_WORDALIGN(bpf_hdr->bh_hdrlen + bpf_hdr->bh_caplen);
			const byte* const received = ptr + bpf_hdr->bh_hdrlen;

			if (bpf_hdr->bh_caplen >= sizeof(struct ether_header) + PROBE_TAG_SIZE
				&& memcmp(received + sizeof(struct ether_header), tag, PROBE_TAG_SIZE) == 0) {
				memcpy(mac_addr, ((const struct ether_header*)received)->ether_shost,
					ETHER_ADDR_LEN);
				rc = warper_is_mac_addr_hidden(mac_addr) ? EPERM : 0;
				goto cleanup;
			}

			ptr += record_size;
			resp_len -= record_size;
		}
	}

cleanup:
	wfree_s(buffer);

end:
	return rc;
}
#endif

int warper_receive(const warper_t* self)
{
	static const struct timeval timeout = {
		.tv_sec = ARP_TIMEOUT_S,
		.tv_usec = ARP_TIMEOUT_MS * 1000
	};

	int rc = 0;
	
	int fd = warper_get_file_descriptor(self);
	size_t buf_size = warper_get_buf_size(self);

	byte* buffer = walloc_s(buf_size);

	if (!buffer) {
		wlog_if_level(wll_warning, "%s: no %zuB of free memory for network response buffer\n",
			__func__, buf_size);
		rc = EX_OSERR;
		goto end;
	}

	if (ioctl(fd, BIOCSRTIMEOUT, &timeout) == -1) {
		wlog_if_level(wll_warning, "%s:BIOCSRTIMEOUT failed: %s (%d)\n",
			__func__, strerror(errno), errno);
		rc = errno;
		goto cleanup;
	}

	ssize_t resp_len = 0;
	
	wlog_if_level(wll_debug, "Start reading communication device\n");

	while ((resp_len = read(fd, buffer, buf_size)) > 0) {
		wlog(wll_trace, "Received ARP response length == %ld\n", resp_len);
		const byte* ptr = buffer;
		// One read() may return several records, each padded to BPF_ALIGNMENT,
		// which differs between platforms
		while (resp_len >= (ssize_t)sizeof(struct bpf_hdr)) {
			const struct bpf_hdr* bpf_hdr = (const struct bpf_hdr*)ptr;
			const ssize_t record_size = BPF_WORDALIGN(bpf_hdr->bh_hdrlen + bpf_hdr->bh_caplen);

			if (bpf_hdr->bh_caplen >= ARPPCKTSIZ) {
				const size_t ether_arp_offset = bpf_hdr->bh_hdrlen + sizeof(struct ether_header);
				process_arp_response(self, (const struct ether_arp*)(ptr + ether_arp_offset));
			}

			ptr += record_size;
			resp_len -= record_size;
		}
	}

	wlog_if_level(wll_debug, "Finihed reading communication device\n");

	rc = 0;

cleanup:
	wfree_s(buffer);

end:
	return rc;
}
