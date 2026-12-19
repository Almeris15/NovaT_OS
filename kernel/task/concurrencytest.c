/*
 * F1 concurrency and error-path stress task.
 *
 * Runs in the CONCURRENCY_TEST profile on q35 with AHCI storage, xHCI USB
 * (hub, HID keyboard, mass storage) and e1000 networking. Separate kernel
 * tasks drive the storage transport, block cache, USB MSC and IPv4 stack
 * concurrently while the shell polls the USB HID keyboard and the host
 * injects keys and UDP echo traffic. The progress watchdog runs throughout;
 * the task requires every worker to finish, the fixture patterns to verify,
 * the UDP echo to be delivered, ping replies to arrive and the e1000 error
 * counters not to move.
 */
#include <task/concurrencytest.h>

#if defined(CONCURRENCY_TEST) && CONCURRENCY_TEST

#include <stdint.h>
#include <stddef.h>
#include <drivers/serial.h>
#include <drivers/timer.h>
#include <drivers/block.h>
#include <drivers/block_cache.h>
#include <drivers/e1000.h>
#include <drivers/xhci.h>
#include <net/net.h>
#include <task/task.h>
#include <task/watchdog.h>
#include <arch/x86_64/syscall.h>
#include <lib/string.h>

#define CONC_WINDOW_SECONDS 20
#define CONC_WORKERS        5

static volatile int conc_stop;
static volatile int conc_workers_done;
static volatile uint32_t conc_storage_ops;
static volatile uint32_t conc_storage_fail;
static volatile uint32_t conc_cache_ops;
static volatile uint32_t conc_cache_fail;
static volatile uint32_t conc_usb_ops;
static volatile uint32_t conc_usb_fail;
static volatile uint32_t conc_ping_ok;
static volatile uint32_t conc_ping_fail;

static char conc_storage_name[32];
static char conc_usb_name[32];

static int fixture_sector_ok(const uint8_t* sector, uint32_t lba) {
    if (memcmp(sector, "NOVATST0", 8) != 0) return 0;
    uint32_t stored = (uint32_t)sector[8] |
                      ((uint32_t)sector[9] << 8) |
                      ((uint32_t)sector[10] << 16) |
                      ((uint32_t)sector[11] << 24);
    uint32_t inv = (uint32_t)sector[12] |
                   ((uint32_t)sector[13] << 8) |
                   ((uint32_t)sector[14] << 16) |
                   ((uint32_t)sector[15] << 24);
    if (stored != lba || inv != ~lba) return 0;
    for (uint32_t i = 16; i < 512; i++) {
        if (sector[i] != (uint8_t)((lba * 7u + i * 13u) & 0xFFu)) return 0;
    }
    return 1;
}

/* Locate a fixture-backed block device. `want_usb` selects the USB MSC name
 * prefix; the other worker selects the AHCI/ATA disk. */
static int find_fixture_device(int want_usb, char* out, size_t out_size) {
    if (!out || out_size == 0) return -1;
    int count = block_get_count();
    for (int i = 0; i < count; i++) {
        const char* name = block_get_name(i);
        if (!name) continue;
        int is_usb = strncmp(name, "usb", 3) == 0;
        if (is_usb != want_usb) continue;
        if (block_get_size(name) < 1024ULL) continue;
        uint8_t sector[512];
        if (block_read(name, 0, 1, sector) != 1) continue;
        if (!fixture_sector_ok(sector, 0)) continue;
        size_t len = strlen(name);
        if (len + 1 > out_size) return -1;
        memcpy(out, name, len + 1);
        return 0;
    }
    return -1;
}

static void worker_done(void) {
    __sync_fetch_and_add(&conc_workers_done, 1);
    sys_exit(0);
}

static void storage_worker(void) {
    static const uint32_t lbas[] = { 0, 1, 64, 255, 256, 1023 };
    uint8_t sector[512];
    while (!conc_stop) {
        for (unsigned i = 0; i < sizeof(lbas) / sizeof(lbas[0]); i++) {
            uint32_t lba = lbas[i];
            if (block_read(conc_storage_name, lba, 1, sector) == 1 &&
                fixture_sector_ok(sector, lba)) {
                __sync_fetch_and_add(&conc_storage_ops, 1);
            } else {
                __sync_fetch_and_add(&conc_storage_fail, 1);
            }
            watchdog_kick();
            if (conc_stop) break;
        }
        task_sleep_ms(1);
    }
    worker_done();
}

static void cache_worker(void) {
    uint8_t sector[512];
    while (!conc_stop) {
        for (uint32_t lba = 0; lba < 32; lba++) {
            if (block_cache_read(conc_storage_name, lba, sector) == 512 &&
                fixture_sector_ok(sector, lba)) {
                __sync_fetch_and_add(&conc_cache_ops, 1);
            } else {
                __sync_fetch_and_add(&conc_cache_fail, 1);
            }
            watchdog_kick();
            if (conc_stop) break;
        }
        task_sleep_ms(1);
    }
    worker_done();
}

static void usb_worker(void) {
    static const uint32_t lbas[] = { 0, 1, 16, 255, 1023 };
    uint8_t sector[512];
    while (!conc_stop) {
        for (unsigned i = 0; i < sizeof(lbas) / sizeof(lbas[0]); i++) {
            uint32_t lba = lbas[i];
            if (block_read(conc_usb_name, lba, 1, sector) == 1 &&
                fixture_sector_ok(sector, lba)) {
                __sync_fetch_and_add(&conc_usb_ops, 1);
            } else {
                __sync_fetch_and_add(&conc_usb_fail, 1);
            }
            watchdog_kick();
            if (conc_stop) break;
        }
        task_sleep_ms(1);
    }
    worker_done();
}

static void net_echo_worker(void) {
    while (!conc_stop) {
        net_poll();
        watchdog_kick();
        task_sleep_ms(2);
    }
    worker_done();
}

static void net_ping_worker(void) {
    for (int i = 0; i < 4 && !conc_stop; i++) {
        uint32_t rtt = 0;
        if (net_ping(NET_DEFAULT_GATEWAY, 2500, &rtt) == 0) {
            __sync_fetch_and_add(&conc_ping_ok, 1);
        } else {
            __sync_fetch_and_add(&conc_ping_fail, 1);
        }
        for (int j = 0; j < 10 && !conc_stop; j++) {
            watchdog_kick();
            task_sleep_ms(10);
        }
    }
    worker_done();
}

static task_t* spawn_worker(const char* name, void (*entry)(void), int priority) {
    task_t* task = task_create(name);
    if (!task) return NULL;
    task_set_entry(task, entry);
    task->priority = priority;
    return task;
}

void concurrency_selftest_task(void) {
    int failures = 0;
    serial_puts("[concurrency-test] suite start\n");

    watchdog_init();
    task_t* watchdog = task_create("conc-watchdog");
    if (watchdog) {
        task_set_entry(watchdog, watchdog_task);
        watchdog->priority = 13;
    }

    if (!net_present()) {
        serial_puts("[concurrency-test] FAIL: no supported NIC\n");
        watchdog_disarm();
        sys_exit(1);
        return;
    }
    if (find_fixture_device(0, conc_storage_name, sizeof(conc_storage_name)) != 0) {
        serial_puts("[concurrency-test] FAIL: no storage fixture block device\n");
        watchdog_disarm();
        sys_exit(1);
        return;
    }
    if (find_fixture_device(1, conc_usb_name, sizeof(conc_usb_name)) != 0) {
        serial_puts("[concurrency-test] FAIL: no USB fixture block device\n");
        watchdog_disarm();
        sys_exit(1);
        return;
    }
    if (!xhci_ready() || xhci_hid_report_count() < 1) {
        serial_puts("[concurrency-test] FAIL: USB HID keyboard not ready\n");
        watchdog_disarm();
        sys_exit(1);
        return;
    }

    serial_printf("[concurrency-test] storage device=%s\n", conc_storage_name);
    serial_printf("[concurrency-test] usb device=%s\n", conc_usb_name);

    uint64_t echo_before = net_udp_echo_count();
    uint64_t rx_before = e1000_rx_frames();
    uint64_t tx_before = e1000_tx_frames();
    uint64_t rx_err_before = e1000_rx_errors();
    uint64_t tx_err_before = e1000_tx_errors();

    task_t* workers[CONC_WORKERS];
    workers[0] = spawn_worker("conc-storage", storage_worker, 11);
    workers[1] = spawn_worker("conc-cache", cache_worker, 12);
    workers[2] = spawn_worker("conc-usb", usb_worker, 11);
    workers[3] = spawn_worker("conc-netpoll", net_echo_worker, 14);
    workers[4] = spawn_worker("conc-netping", net_ping_worker, 14);
    for (int i = 0; i < CONC_WORKERS; i++) {
        if (!workers[i]) {
            serial_printf("[concurrency-test] FAIL: cannot create worker %d\n", i);
            conc_stop = 1;
            watchdog_disarm();
            sys_exit(1);
            return;
        }
    }

    serial_puts("[concurrency-test] ready\n");

    uint64_t start = timer_get_ticks();
    uint64_t window = (uint64_t)CONC_WINDOW_SECONDS * 100ULL;
    int echo_seen = 0;
    while (timer_get_ticks() - start < window) {
        watchdog_kick();
        if (!echo_seen && net_udp_echo_count() > echo_before) echo_seen = 1;
        task_sleep_ms(5);
    }

    conc_stop = 1;
    uint64_t join_start = timer_get_ticks();
    while (conc_workers_done < CONC_WORKERS &&
           timer_get_ticks() - join_start < 1500) {
        watchdog_kick();
        task_sleep_ms(5);
    }
    int all_done = conc_workers_done == CONC_WORKERS;

    if (!echo_seen && net_udp_echo_count() > echo_before) echo_seen = 1;

    /* Give the receive ring one final drain before sampling error counters. */
    net_poll();
    const net_info_t* info = net_info();
    uint64_t rx_after = e1000_rx_frames();
    uint64_t tx_after = e1000_tx_frames();
    uint64_t rx_err_after = e1000_rx_errors();
    uint64_t tx_err_after = e1000_tx_errors();

    serial_printf("[concurrency-test] iter storage=%u cache=%u usb=%u ping=%u\n",
                  (unsigned)conc_storage_ops, (unsigned)conc_cache_ops,
                  (unsigned)conc_usb_ops, (unsigned)conc_ping_ok);

    if (!all_done) {
        serial_printf("[concurrency-test] FAIL: workers did not exit (%d/%d)\n",
                      (int)conc_workers_done, CONC_WORKERS);
        failures++;
    }
    if (conc_storage_ops == 0 || conc_storage_fail != 0) {
        serial_printf("[concurrency-test] FAIL: storage ops=%u fail=%u\n",
                      (unsigned)conc_storage_ops,
                      (unsigned)conc_storage_fail);
        failures++;
    } else {
        serial_puts("[concurrency-test] storage PASS\n");
    }
    if (conc_cache_ops == 0 || conc_cache_fail != 0) {
        serial_printf("[concurrency-test] FAIL: cache ops=%u fail=%u\n",
                      (unsigned)conc_cache_ops,
                      (unsigned)conc_cache_fail);
        failures++;
    } else {
        serial_puts("[concurrency-test] cache PASS\n");
    }
    if (conc_usb_ops == 0 || conc_usb_fail != 0) {
        serial_printf("[concurrency-test] FAIL: usb ops=%u fail=%u\n",
                      (unsigned)conc_usb_ops, (unsigned)conc_usb_fail);
        failures++;
    } else {
        serial_puts("[concurrency-test] usb PASS\n");
    }
    if (!echo_seen) {
        serial_puts("[concurrency-test] FAIL: no UDP echo observed\n");
        failures++;
    } else {
        serial_puts("[concurrency-test] network echo PASS\n");
    }
    if (conc_ping_ok == 0 || conc_ping_fail != 0) {
        serial_printf("[concurrency-test] FAIL: ping ok=%u fail=%u\n",
                      (unsigned)conc_ping_ok, (unsigned)conc_ping_fail);
        failures++;
    } else {
        serial_puts("[concurrency-test] network ping PASS\n");
    }
    if (rx_err_after != rx_err_before || tx_err_after != tx_err_before) {
        serial_printf("[concurrency-test] FAIL: nic errors rx %llu->%llu tx %llu->%llu\n",
                      (unsigned long long)rx_err_before,
                      (unsigned long long)rx_err_after,
                      (unsigned long long)tx_err_before,
                      (unsigned long long)tx_err_after);
        failures++;
    } else if (rx_after < rx_before || tx_after < tx_before ||
               info->rx_packets != rx_after || info->tx_packets != tx_after) {
        serial_printf("[concurrency-test] FAIL: nic counters drift rx=%llu tx=%llu\n",
                      (unsigned long long)rx_after,
                      (unsigned long long)tx_after);
        failures++;
    } else {
        serial_printf("[concurrency-test] counters PASS rx=%llu tx=%llu\n",
                      (unsigned long long)rx_after,
                      (unsigned long long)tx_after);
    }
    if (watchdog_stall_count() != 0) {
        serial_printf("[concurrency-test] FAIL: watchdog stalls=%u\n",
                      (unsigned)watchdog_stall_count());
        failures++;
    } else {
        serial_puts("[concurrency-test] watchdog PASS\n");
    }

    watchdog_disarm();
    if (failures == 0) {
        serial_puts("[concurrency-test] PASS\n");
        sys_exit(0);
    } else {
        serial_printf("[concurrency-test] FAIL: %d check(s) failed\n", failures);
        sys_exit(1);
    }
}

#else

void concurrency_selftest_task(void) {
}

#endif /* CONCURRENCY_TEST */
