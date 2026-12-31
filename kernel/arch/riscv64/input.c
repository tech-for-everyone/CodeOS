/* RISC-V virt input: virtio-mmio keyboard/tablet + serial console keys.
 * Minimal polling driver (no PLIC/interrupts). */
#include "input.h"
#include "serial.h"
#include "io.h"
#include "fb.h"
#include "../kernel/kprintf.h"

#define VIRTIO_MMIO_BASE   0x10001000ULL
#define VIRTIO_MMIO_STRIDE 0x1000ULL
#define VIRTIO_MMIO_SLOTS  8
#define VIRTIO_ID_INPUT    18

#define VIO_MAGIC 0x000
#define VIO_VERSION 0x004
#define VIO_DEVICE_ID 0x008
#define VIO_DEVICE_FEATURES 0x010
#define VIO_DEVICE_FEATURES_SEL 0x014
#define VIO_DRIVER_FEATURES 0x020
#define VIO_DRIVER_FEATURES_SEL 0x024
#define VIO_QUEUE_SEL 0x030
#define VIO_QUEUE_NUM_MAX 0x034
#define VIO_QUEUE_NUM 0x038
#define VIO_QUEUE_READY 0x044
#define VIO_QUEUE_NOTIFY 0x050
#define VIO_STATUS 0x070
#define VIO_QUEUE_DESC_LOW 0x080
#define VIO_QUEUE_DESC_HIGH 0x084
#define VIO_QUEUE_DRIVER_LOW 0x090
#define VIO_QUEUE_DRIVER_HIGH 0x094
#define VIO_QUEUE_DEVICE_LOW 0x0A0
#define VIO_QUEUE_DEVICE_HIGH 0x0A4
#define VIO_CONFIG 0x100

#define VIO_STATUS_ACK 1
#define VIO_STATUS_DRIVER 2
#define VIO_STATUS_FEATURES_OK 8
#define VIO_STATUS_DRIVER_OK 4

#define VQ_N 16
#define VRING_DESC_F_WRITE 2

#define EV_SYN 0
#define EV_KEY 1
#define EV_ABS 3
#define ABS_X 0
#define ABS_Y 1
#define BTN_LEFT 0x110
#define BTN_TOUCH 0x14a

typedef struct { uint16_t type; uint16_t code; uint32_t value; } vio_event_t;
typedef struct { uint64_t addr; uint32_t len; uint16_t flags; uint16_t next; } vq_desc_t;
typedef struct { uint16_t flags; uint16_t idx; uint16_t ring[VQ_N]; uint16_t used_event; } vq_avail_t;
typedef struct { uint32_t id; uint32_t len; } vq_used_elem_t;
typedef struct { uint16_t flags; uint16_t idx; vq_used_elem_t ring[VQ_N]; uint16_t avail_event; } vq_used_t;

typedef struct {
    uint64_t base;
    int present, is_pointer;
    uint16_t qnum;
    uint32_t abs_max_x, abs_max_y;
    vq_desc_t desc[VQ_N] __attribute__((aligned(16)));
    vq_avail_t avail __attribute__((aligned(16)));
    vq_used_t used __attribute__((aligned(16)));
    vio_event_t evbuf[VQ_N] __attribute__((aligned(8)));
    uint16_t last_used;
    int have_pos, pending_move, pending_btn;
    uint32_t pos_x, pos_y;
} vio_input_t;

static vio_input_t devs[4];
static int dev_count;

#define IN_Q 64
static input_event_t q[IN_Q];
static int qh, qt;
static void q_push(const input_event_t *e){ int n=(qh+1)%IN_Q; if(n==qt) return; q[qh]=*e; qh=n; }
static int q_pop(input_event_t *e){ if(qt==qh) return 0; *e=q[qt]; qt=(qt+1)%IN_Q; return 1; }

static inline uint32_t r32(vio_input_t *d, uint32_t off){ return mmio_read32(d->base+off); }
static inline void w32(vio_input_t *d, uint32_t off, uint32_t v){ mmio_write32(d->base+off,v); }

static int vio_vq_setup(vio_input_t *d) {
    w32(d, VIO_QUEUE_SEL, 0);
    uint32_t max = r32(d, VIO_QUEUE_NUM_MAX);
    if (max == 0) return 0;
    uint16_t num = max < VQ_N ? (uint16_t)max : VQ_N;
    d->qnum = num;
    w32(d, VIO_QUEUE_NUM, num);
    uint64_t da=(uint64_t)(uintptr_t)d->desc, aa=(uint64_t)(uintptr_t)&d->avail, ua=(uint64_t)(uintptr_t)&d->used;
    w32(d,VIO_QUEUE_DESC_LOW,(uint32_t)da); w32(d,VIO_QUEUE_DESC_HIGH,(uint32_t)(da>>32));
    w32(d,VIO_QUEUE_DRIVER_LOW,(uint32_t)aa); w32(d,VIO_QUEUE_DRIVER_HIGH,(uint32_t)(aa>>32));
    w32(d,VIO_QUEUE_DEVICE_LOW,(uint32_t)ua); w32(d,VIO_QUEUE_DEVICE_HIGH,(uint32_t)(ua>>32));
    for (uint16_t i=0;i<num;i++) {
        d->desc[i].addr = (uint64_t)(uintptr_t)&d->evbuf[i];
        d->desc[i].len = sizeof(vio_event_t);
        d->desc[i].flags = VRING_DESC_F_WRITE;
        d->desc[i].next = 0;
        d->avail.ring[i] = i;
    }
    __asm__ volatile("fence rw, rw" ::: "memory");
    d->avail.idx = num;
    w32(d, VIO_QUEUE_READY, 1);
    return 1;
}

static void vio_read_config(vio_input_t *d) {
    /* Read abs info for ABS_X/ABS_Y from config space if present.
     * QEMU virtio-input config: select/sub/size + payload. */
    volatile uint8_t *cfg = (volatile uint8_t *)(uintptr_t)(d->base + VIO_CONFIG);
    /* select = VIO_CFG_ABS_INFO (0x12), sub = ABS_X */
    cfg[0] = 0x12; cfg[1] = ABS_X; cfg[2] = 0;
    __asm__ volatile("fence rw, rw" ::: "memory");
    uint8_t sz = cfg[2];
    if (sz >= 5) {
        d->abs_max_x = *(volatile uint32_t *)(cfg + 8 + 4); /* max at offset 4 in absinfo */
        d->is_pointer = 1;
    }
    cfg[0] = 0x12; cfg[1] = ABS_Y; cfg[2] = 0;
    __asm__ volatile("fence rw, rw" ::: "memory");
    sz = cfg[2];
    if (sz >= 5) {
        d->abs_max_y = *(volatile uint32_t *)(cfg + 8 + 4);
        d->is_pointer = 1;
    }
    if (d->abs_max_x == 0) d->abs_max_x = 32767;
    if (d->abs_max_y == 0) d->abs_max_y = 32767;
}

static int vio_init(vio_input_t *d, uint64_t base) {
    d->base = base;
    uint32_t ver = mmio_read32(base + VIO_VERSION);
    if (mmio_read32(base + VIO_MAGIC) != 0x74726976) return 0;
    if (ver != 1 && ver != 2) return 0;
    if (mmio_read32(base + VIO_DEVICE_ID) != VIRTIO_ID_INPUT) return 0;
    w32(d, VIO_STATUS, 0);
    w32(d, VIO_STATUS, VIO_STATUS_ACK);
    w32(d, VIO_STATUS, VIO_STATUS_ACK | VIO_STATUS_DRIVER);
    /* no feature negotiation needed */
    w32(d, VIO_DEVICE_FEATURES_SEL, 0); (void)r32(d, VIO_DEVICE_FEATURES);
    w32(d, VIO_DRIVER_FEATURES_SEL, 0); w32(d, VIO_DRIVER_FEATURES, 0);
    w32(d, VIO_DEVICE_FEATURES_SEL, 1); (void)r32(d, VIO_DEVICE_FEATURES);
    w32(d, VIO_DRIVER_FEATURES_SEL, 1); w32(d, VIO_DRIVER_FEATURES, 0);
    w32(d, VIO_STATUS, VIO_STATUS_ACK | VIO_STATUS_DRIVER | VIO_STATUS_FEATURES_OK);
    if (!(r32(d, VIO_STATUS) & VIO_STATUS_FEATURES_OK)) return 0;
    if (!vio_vq_setup(d)) return 0;
    vio_read_config(d);
    w32(d, VIO_STATUS, VIO_STATUS_ACK | VIO_STATUS_DRIVER | VIO_STATUS_FEATURES_OK | VIO_STATUS_DRIVER_OK);
    d->present = 1;
    d->pending_btn = -1;
    return 1;
}

static void emit_ptr(vio_input_t *d) {
    if (!d->have_pos) return;
    uint32_t w = fb_getwidth(); if (!w) w = 1024;
    uint32_t h = fb_getheight(); if (!h) h = 768;
    int16_t x = (int16_t)((uint64_t)d->pos_x * w / (d->abs_max_x ? d->abs_max_x : 1));
    int16_t y = (int16_t)((uint64_t)d->pos_y * h / (d->abs_max_y ? d->abs_max_y : 1));
    if (d->pending_btn == 1) q_push(&(input_event_t){.type=IN_TOUCH_DOWN,.x=x,.y=y,.key=0});
    else if (d->pending_btn == 0) q_push(&(input_event_t){.type=IN_TOUCH_UP,.x=x,.y=y,.key=0});
    else if (d->pending_move) q_push(&(input_event_t){.type=IN_TOUCH_MOVE,.x=x,.y=y,.key=0});
    d->pending_move = 0; d->pending_btn = -1;
}

static int keycode_to_ascii(uint16_t code) {
    /* minimal set for shell use */
    static const char map[128] = {
        [2]='1',[3]='2',[4]='3',[5]='4',[6]='5',[7]='6',[8]='7',[9]='8',[10]='9',[11]='0',
        [12]='-',[13]='=',[14]=0x7f,[16]='q',[17]='w',[18]='e',[19]='r',[20]='t',[21]='y',[22]='u',[23]='i',[24]='o',[25]='p',
        [30]='a',[31]='s',[32]='d',[33]='f',[34]='g',[35]='h',[36]='j',[37]='k',[38]='l',[39]=';',[40]='\'',
        [44]='z',[45]='x',[46]='c',[47]='v',[48]='b',[49]='n',[50]='m',[51]=',',[52]='.',[53]='/',[57]=' ',
        [28]='\n',[1]=0x1b
    };
    if (code == 103) return IN_KEY_UP;
    if (code == 108) return IN_KEY_DOWN;
    if (code == 105) return IN_KEY_LEFT;
    if (code == 106) return IN_KEY_RIGHT;
    if (code < 128 && map[code]) return (unsigned char)map[code];
    return 0;
}

static void vio_poll_dev(vio_input_t *d) {
    if (!d->present) return;
    __asm__ volatile("fence rw, rw" ::: "memory");
    while (d->last_used != d->used.idx) {
        uint16_t idx = d->last_used % d->qnum;
        vio_event_t *e = &d->evbuf[idx];
        if (e->type == EV_ABS) {
            if (e->code == ABS_X) { d->pos_x = e->value; d->have_pos = 1; d->pending_move = 1; }
            else if (e->code == ABS_Y) { d->pos_y = e->value; d->have_pos = 1; d->pending_move = 1; }
        } else if (e->type == EV_KEY) {
            if (e->code == BTN_LEFT || e->code == BTN_TOUCH) {
                if (e->value) d->pending_btn = 1; else d->pending_btn = 0;
            } else if (e->value) {
                int k = keycode_to_ascii(e->code);
                if (k) q_push(&(input_event_t){.type=IN_KEY,.x=0,.y=0,.key=(int16_t)k});
            }
        } else if (e->type == EV_SYN) {
            emit_ptr(d);
        }
        d->last_used++;
    }
}

void input_init(void) {
    qh = qt = 0; dev_count = 0;
    for (int i = 0; i < VIRTIO_MMIO_SLOTS && dev_count < 4; i++) {
        uint64_t base = VIRTIO_MMIO_BASE + (uint64_t)i * VIRTIO_MMIO_STRIDE;
        uint32_t magic = mmio_read32(base + VIO_MAGIC);
        uint32_t ver = mmio_read32(base + VIO_VERSION);
        uint32_t id = mmio_read32(base + VIO_DEVICE_ID);
        if (magic != 0x74726976) continue;
        if (id == 0) continue;
        kprintf("input: virtio-mmio slot %d @ 0x%lx ver=%u id=%u\n", i, base, ver, id);
        if (id != VIRTIO_ID_INPUT) continue;
        if (ver == 2 && vio_init(&devs[dev_count], base)) {
            kprintf("input: virtio-input ready (%s)\n", devs[dev_count].is_pointer ? "pointer" : "keyboard");
            dev_count++;
        } else {
            kprintf("input: virtio-input @ 0x%lx skipped (ver=%u, needs v2/mmio modern)\n", base, ver);
        }
    }
    if (dev_count == 0) kprintf("input: no virtio-input devices (serial keys still available)\n");
}

static int ser_state;
static void serial_pump(void) {
    while (serial_available()) {
        int c = (unsigned char)serial_readchar();
        if (ser_state == 1) {
            if (c == '[') { ser_state = 2; continue; }
            ser_state = 0;
            q_push(&(input_event_t){.type=IN_KEY,.key=IN_KEY_BACK});
        }
        if (ser_state == 2) {
            ser_state = 0;
            if (c=='A') q_push(&(input_event_t){.type=IN_KEY,.key=IN_KEY_UP});
            else if (c=='B') q_push(&(input_event_t){.type=IN_KEY,.key=IN_KEY_DOWN});
            else if (c=='C') q_push(&(input_event_t){.type=IN_KEY,.key=IN_KEY_RIGHT});
            else if (c=='D') q_push(&(input_event_t){.type=IN_KEY,.key=IN_KEY_LEFT});
            continue;
        }
        if (c == 0x1b) { ser_state = 1; continue; }
        if (c == '\r' || c == '\n') { q_push(&(input_event_t){.type=IN_KEY,.key=IN_KEY_ENTER}); continue; }
        if (c == 0x7f || c == 0x08) { q_push(&(input_event_t){.type=IN_KEY,.key=IN_KEY_BACK}); continue; }
        if (c >= 32 && c < 127) q_push(&(input_event_t){.type=IN_KEY,.key=(int16_t)c});
    }
}

int input_poll(input_event_t *out) {
    for (int i = 0; i < dev_count; i++) vio_poll_dev(&devs[i]);
    serial_pump();
    return q_pop(out);
}
