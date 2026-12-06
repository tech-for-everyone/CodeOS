#ifndef NVIDIA_IDS_H
#define NVIDIA_IDS_H

#include "types.h"

/*
 * NVIDIA PCI vendor/device -> product name.
 *
 * The table is generated from the vendored nvdriver product matrix
 * (580.178.04) by kernel/scripts/gen_nvidia_ids.py.  It replaces the old
 * hand-written list, which covered roughly 30 of the 450 shipping device IDs.
 */

/* Returns the canonical product name for an NVIDIA device ID, or NULL. */
const char *nvidia_lookup_device_name(uint16_t devid);

/* Number of device IDs in the generated table (for tests and telemetry). */
int nvidia_pci_name_count(void);

#endif /* NVIDIA_IDS_H */
