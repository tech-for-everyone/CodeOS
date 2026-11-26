/* rpi_test.c — host test for ARM64 FDT parsing and Raspberry Pi discovery.
 *
 * The point of this test is that it compiles the *real* arch/arm64/fdt.c and
 * arch/arm64/rpi.c against the checked-in DTB fixtures.  A host-only copy of
 * the parser would drift from the kernel, which is exactly how the wrong FDT
 * header offsets survived: the kernel read off_dt_strings as structure size,
 * saw an empty strings block, and silently detected nothing. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdt.h"
#include "rpi.h"

/* The two symbols rpi.c needs that do not exist on the host. */
void kprintf(const char *fmt, ...) { (void)fmt; }

static uint64_t host_mailbox_base;
void mailbox_set_base(uint64_t base) { host_mailbox_base = base; }
uint64_t mailbox_base(void) { return host_mailbox_base; }
int mailbox_call(uint8_t channel, uint32_t *buffer) {
    (void)channel;
    (void)buffer;
    return 0;
}

static int failures;

#define CHECK(cond, what)                                                      \
    do {                                                                       \
        if (cond) {                                                            \
            printf("ok  : %s\n", what);                                        \
        } else {                                                               \
            printf("FAIL: %s\n", what);                                        \
            failures++;                                                        \
        }                                                                      \
    } while (0)

static uint8_t *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n <= 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    uint8_t *buf = malloc((size_t)n);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *len = (size_t)n;
    return buf;
}

static void check_board(const char *path, const char *name, int backend,
                        uint64_t uart, uint32_t clock, uint64_t mbox,
                        const char *stdout_path_expected) {
    size_t len = 0;
    uint8_t *dtb = read_file(path, &len);
    if (!dtb) {
        printf("FAIL: cannot read %s\n", path);
        failures++;
        return;
    }

    rpi_detect(dtb);
    const rpi_board_t *b = rpi_board();
    printf("--  : %s\n", path);
    CHECK(b->detected == 1, "board detected from root compatible");
    if (b->detected) {
        CHECK(strcmp(b->name, name) == 0, "board name");
        CHECK(b->uart_backend == backend, "console backend from stdout-path");
        CHECK(b->uart_base == uart, "UART address translated through ranges");
        CHECK(b->uart_clock == clock, "console clock from board profile");
        CHECK(b->mailbox_base == mbox, "mailbox address translated through ranges");
        CHECK(mailbox_base() == mbox, "mailbox driver gets the discovered base");
    }

    char stdout_path[64];
    CHECK(fdt_get_stdout_path(stdout_path, sizeof(stdout_path)) == 1,
          "stdout-path read from /chosen");
    CHECK(strcmp(stdout_path, stdout_path_expected) == 0,
          "stdout-path matches the fixture");

    free(dtb);
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : "kernel/dts";
    char path[512];

    snprintf(path, sizeof(path), "%s/raspi3b.dtb", dir);
    check_board(path, "Raspberry Pi 3 Model B", SERIAL_PL011,
                0x3f201000ULL, 3000000, 0x3f00b880ULL, "serial0");

    snprintf(path, sizeof(path), "%s/raspi4b.dtb", dir);
    check_board(path, "Raspberry Pi 4 Model B", SERIAL_PL011,
                0xfe201000ULL, 3000000, 0xfe00b880ULL, "serial0");

    snprintf(path, sizeof(path), "%s/raspberrypi-zero2w.dtb", dir);
    check_board(path, "Raspberry Pi Zero 2 W", SERIAL_AUX_UART,
                0x3f215040ULL, 250000000, 0x3f00b880ULL, "serial1");

    snprintf(path, sizeof(path), "%s/raspberrypi5.dtb", dir);
    check_board(path, "Raspberry Pi 5", SERIAL_PL011,
                0x107d001000ULL, 9216000, 0x107c013880ULL, "serial10");

    /* Negative control: a blob that is not an FDT must leave the board
     * undecided and must not invent a console or mailbox address. */
    uint8_t junk[64];
    memset(junk, 0xa5, sizeof(junk));
    rpi_detect(junk);
    CHECK(rpi_available() == 0, "invalid blob is not detected as a Pi");
    CHECK(rpi_board()->uart_base == 0, "invalid blob leaves no UART selected");

    if (failures) {
        printf("%d Raspberry Pi FDT checks failed\n", failures);
        return 1;
    }
    printf("Raspberry Pi FDT checks passed\n");
    return 0;
}
