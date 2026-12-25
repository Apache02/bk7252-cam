#include "app/ota.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <FreeRTOS.h>
#include <task.h>

#include "board.h"
#include "hardware/flash.h"
#include "hardware/wdt.h"
#include "utils/crc32.h"

#include "app/camera_source.h"
#include "app/power.h"

namespace {

// Raw flash offsets. The partition table gives `download` 0xCC000 bytes, but the last sector of that is the
// RF calibration of this unit, so the space ends before it.
constexpr uint32_t DOWNLOAD_ADDR  = 0x132000;
constexpr uint32_t DOWNLOAD_SIZE  = 0x0CB000;
constexpr uint32_t RF_CALIBRATION = 0x1FD000;
static_assert(DOWNLOAD_ADDR + DOWNLOAD_SIZE == RF_CALIBRATION);

// Logical offsets, with the CRC bytes left out: the bootloader's `download` entry and the app's header.
constexpr uint32_t DOWNLOAD_ENTRY_ADDR = 0x00D2CC;
constexpr uint32_t APP_HEADER_ADDR     = 0x11FFA0;

constexpr uint16_t ALGO_AES256 = 2;
constexpr uint32_t AES_BLOCK   = 16;

constexpr uint32_t CAMERA_STOP_MS = 15000;

// The server limits only the wait for the next bytes, so a slow client could hold the update for hours.
// The time is checked between pieces.
constexpr uint32_t UPLOAD_MS   = 120000;
constexpr uint32_t DRAIN_MS    = 10000;
constexpr uint32_t REPLY_MS    = 3000;
constexpr uint32_t PIECE_BYTES = 512;

struct PackageHeader {
    char     magic[4];
    uint16_t algo;
    uint16_t algo2;
    uint32_t timestamp;
    char     name[16];
    char     version[24];
    char     serial[24];
    uint32_t body_crc;
    uint32_t raw_hash;
    uint32_t raw_size;
    uint32_t body_size;
    uint32_t header_crc;
};
static_assert(sizeof(PackageHeader) == 0x60);

struct PartitionEntry {
    char     magic[4];
    char     name[24];
    char     device[24];
    uint32_t offset;
    uint32_t size;
};
static_assert(sizeof(PartitionEntry) == 60);

constexpr PartitionEntry DOWNLOAD_ENTRY = {
    .magic  = {'0', '1', 'P', 'E'},
    .name   = "download",
    .device = "beken_onchip",
    .offset = DOWNLOAD_ADDR,
    .size   = 0xCC000,
};

struct Result {
    int         status;
    const char *message;
};

volatile bool g_active = false;

// ---- Flash -----------------------------------------------------------------

// Every erase and write of this file goes through the two functions below, and nothing outside the
// partition passes this check. Offsets are from the start of the partition.
bool in_download(const uint32_t offset, const uint32_t size) {
    return size <= DOWNLOAD_SIZE && offset <= DOWNLOAD_SIZE - size;
}

bool download_erase_sector(const uint32_t offset) {
    if (offset % FLASH_SECTOR_SIZE != 0 || !in_download(offset, FLASH_SECTOR_SIZE)) return false;
    flash_erase_sector(DOWNLOAD_ADDR + offset);
    return true;
}

bool download_write(const uint32_t offset, const void *data, const uint32_t size) {
    if (!in_download(offset, size)) return false;
    flash_write(DOWNLOAD_ADDR + offset, static_cast<const uint8_t *>(data), size);
    return true;
}

// Reads the CRC layout: 32 data bytes, then 2 bytes of CRC.
void read_logical(uint32_t addr, void *dst, uint32_t size) {
    auto *out = static_cast<uint8_t *>(dst);
    while (size > 0) {
        const uint32_t offset = addr % 32;
        const uint32_t n      = size < 32 - offset ? size : 32 - offset;
        flash_read(addr / 32 * 34 + offset, out, n);
        addr += n;
        out += n;
        size -= n;
    }
}

// Other vendor bootloaders keep `download` elsewhere, and there this address may belong to the running app.
bool bootloader_supported() {
    PartitionEntry entry;
    read_logical(DOWNLOAD_ENTRY_ADDR, &entry, sizeof(entry));
    return memcmp(&entry, &DOWNLOAD_ENTRY, sizeof(entry)) == 0;
}

bool is_package(const PackageHeader &header) { return memcmp(header.magic, "RBL", sizeof(header.magic)) == 0; }

bool is_installed(const PackageHeader &header) {
    PackageHeader installed;
    read_logical(APP_HEADER_ADDR, &installed, sizeof(installed));
    return memcmp(&installed, &header, sizeof(header)) == 0;
}

// ---- Update ----------------------------------------------------------------

// The bootloader makes the same checks, and before it erases the app it also decrypts the whole package and
// compares the hash of the result.
const char *check_header(const PackageHeader &header, const uint32_t length) {
    if (!is_package(header)) return "not an update package";
    if (crc32(reinterpret_cast<const uint8_t *>(&header), offsetof(PackageHeader, header_crc)) != header.header_crc) {
        return "the package header is damaged";
    }
    if (header.algo != ALGO_AES256) return "the package is not AES256 without compression";
    if (strncmp(header.name, "app", sizeof(header.name)) != 0) return "the package is not for the app partition";
    if (header.body_size != length - sizeof(header) || header.body_size % AES_BLOCK != 0 ||
        header.raw_size > header.body_size || header.body_size - header.raw_size >= AES_BLOCK) {
        return "the package has a wrong size";
    }
    if (is_installed(header)) return "same package as the last OTA install, pack it again";
    return nullptr;
}

uint32_t stored_body_crc(uint8_t *buf, const uint32_t length) {
    uint32_t crc = crc32_init();
    for (uint32_t offset = sizeof(PackageHeader); offset < length;) {
        const uint32_t n = length - offset < FLASH_SECTOR_SIZE ? length - offset : FLASH_SECTOR_SIZE;
        flash_read(DOWNLOAD_ADDR + offset, buf, n);
        crc = crc32_update(crc, buf, n);
        offset += n;
        vTaskDelay(1); // the watchdog task has a lower priority
    }
    return crc32_final(crc);
}

// Returns nullptr, or why the bytes did not come.
const char *read_body(const http_request_t *request, void *dst, const uint32_t size, const TickType_t deadline) {
    auto *out = static_cast<uint8_t *>(dst);
    for (uint32_t done = 0; done < size;) {
        if (xTaskGetTickCount() >= deadline) return "the upload took too long";
        const uint32_t n = size - done < PIECE_BYTES ? size - done : PIECE_BYTES;
        if (http_request_read_body(request, out + done, n) != static_cast<int>(n)) return "the upload was interrupted";
        done += n;
    }
    return nullptr;
}

// `buf` holds one sector.
Result receive(const http_request_t *request, uint8_t *buf) {
    const uint32_t length = request->content_length;
    if (!bootloader_supported()) return {500, "this bootloader is not supported"};

    const TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(UPLOAD_MS);
    PackageHeader    header;
    if (const char *error = read_body(request, &header, sizeof(header), deadline)) return {400, error};
    if (const char *error = check_header(header, length)) return {400, error};

#ifdef CAMERA_I2C
    if (!camera_source_suspend(CAMERA_STOP_MS)) return {503, "the camera did not stop"};
#endif
    // A settings write that began before g_active was set ends within this time.
    vTaskDelay(pdMS_TO_TICKS(1000));

    printf("[ota] receiving %lu bytes\r\n", static_cast<unsigned long>(length));

    // Without a header the bootloader sees no package. The old one is erased first and the new one written
    // last, so an update cut short at any point leaves the app as it is.
    flash_unprotect();
    if (!download_erase_sector(0)) return {500, "flash address out of range"};

    for (uint32_t offset = sizeof(header); offset < length;) {
        // The erase and the writes below stall the CPU, and the watchdog task has a lower priority.
        taskENTER_CRITICAL();
        wdt_ping();
        taskEXIT_CRITICAL();

        const uint32_t room = FLASH_SECTOR_SIZE - offset % FLASH_SECTOR_SIZE;
        const uint32_t n    = length - offset < room ? length - offset : room;
        if (const char *error = read_body(request, buf, n, deadline)) return {400, error};

        if (offset % FLASH_SECTOR_SIZE == 0 && !download_erase_sector(offset)) {
            return {500, "flash address out of range"};
        }
        if (!download_write(offset, buf, n)) return {500, "flash address out of range"};
        offset += n;
        vTaskDelay(1);
    }

    if (stored_body_crc(buf, length) != header.body_crc) return {400, "the stored package does not match its CRC"};

    PackageHeader stored;
    if (!download_write(0, &header, sizeof(header))) return {500, "flash address out of range"};
    flash_read(DOWNLOAD_ADDR, reinterpret_cast<uint8_t *>(&stored), sizeof(stored));
    if (memcmp(&stored, &header, sizeof(header)) != 0) {
        download_erase_sector(0);
        return {500, "the package header was not stored"};
    }
    return {200, "stored, rebooting to install"};
}

// Closing a connection with unread data resets it, and the client would not see the answer.
void drain(const http_request_t *request, uint8_t *buf) {
    const TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(DRAIN_MS);
    while (xTaskGetTickCount() < deadline && http_request_read_body(request, buf, PIECE_BYTES) > 0) {
        vTaskDelay(1);
    }
}

void respond(http_response_t *response, const Result &result) {
    printf("[ota] %s\r\n", result.message);
    http_response_set_status(response, result.status);
    http_response_set_content_type(response, "text/plain");
    http_respond_string(response, result.message);
}

} // namespace

bool ota_active() { return g_active; }

void ota_service(const http_request_t *request, http_response_t *response, __unused void *user) {
    if (request->content_length <= sizeof(PackageHeader)) {
        respond(response, {400, "no package in the request"});
        return;
    }
    if (request->content_length > DOWNLOAD_SIZE) {
        respond(response, {413, "the package is too large"});
        return;
    }

    taskENTER_CRITICAL();
    const bool claimed = !g_active && !power_off_active();
    if (claimed) g_active = true;
    taskEXIT_CRITICAL();
    if (!claimed) {
        respond(response, {503, "an update or a power off is already running"});
        return;
    }

    auto  *buf    = static_cast<uint8_t *>(pvPortMalloc(FLASH_SECTOR_SIZE));
    Result result = {500, "out of memory"};
    if (buf) {
        result = receive(request, buf);
        if (result.status != 200) drain(request, buf);
        vPortFree(buf);
    }
    respond(response, result);

    if (result.status == 200) {
        // A lost segment of the answer has to be sent again before the reboot drops the link.
        vTaskDelay(pdMS_TO_TICKS(REPLY_MS));
        taskENTER_CRITICAL();
        wdt_reboot(1000);
        taskEXIT_CRITICAL();
    }

#ifdef CAMERA_I2C
    camera_source_resume();
#endif
    g_active = false;
}

void ota_discard_stale() {
    if (!bootloader_supported()) return;

    PackageHeader header;
    flash_read(DOWNLOAD_ADDR, reinterpret_cast<uint8_t *>(&header), sizeof(header));
    if (!is_package(header)) return;

    printf("[ota] removing a package that %s\r\n",
           is_installed(header) ? "is installed" : "the bootloader did not install");
    flash_unprotect();
    download_erase_sector(0);
}
