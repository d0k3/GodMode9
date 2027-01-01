// DSpico SD protocol based on the open DSpico firmware and DLDI driver
// (LNH-team/dspico-firmware, LNH-team/dspico-dldi), zlib license.
#include "command_dspico.h"
#include "protocol.h"
#include "protocol_ntr.h"
#include "crc32.h"
#include "timer.h"

#define DSPICO_LEN_0    NTRCARD_PAGESIZE_0
#define DSPICO_LEN_4    NTRCARD_PAGESIZE_4
#define DSPICO_LEN_512  NTRCARD_PAGESIZE_512

#define DSPICO_PROBE_TICKS ((u64)(TICKS_PER_SEC * 2))
#define DSPICO_STALL_TICKS ((u64)(TICKS_PER_SEC * 10)) // the card may be busy for a while after a write
#define DSPICO_MAX_WORDS   0x1000 // more than any transfer, ends a data phase that never stops

static u64 sd_size = 0;
static u32 sd_crc = 0; // CRC of sector 0, tells microSD cards apart
static bool sd_dirty = false; // not in ROM mode, needs InitCartRead
static bool sd_ready = false;
static bool probing = false;
static u64 probe_begin;

// the probe has a short overall limit, normal transfers only stop when nothing moves for a long time
static bool DSpico_CartPresent(void) {
    return !(REG_CARDSTATUS & 0x1);
}

static bool DSpico_CanWait(void) {
    return DSpico_CartPresent() &&
        (!probing || (timer_ticks(probe_begin) < DSPICO_PROBE_TICKS));
}

static void DSpico_SetCmd(u64 cmd) {
    for (u32 i = 0; i < 8; i++)
        REG_NTRCARDCMD[i] = (u8) (cmd >> (56 - (8 * i)));
}

static u32 DSpico_Flags(u32 len, u32 latency2, u32 latency1, bool data_descramble) {
    return NTRCARD_ACTIVATE | NTRCARD_nRESET | len | NTRCARD_SEC_CMD |
        NTRCARD_DELAY2(latency2) | NTRCARD_SEC_EN | NTRCARD_DELAY1(latency1) |
        (data_descramble ? NTRCARD_SEC_DAT : 0);
}

static bool DSpico_WaitBusy(void) {
    while (REG_NTRCARDROMCNT & NTRCARD_BUSY)
        if (!DSpico_CanWait()) return false;
    return true;
}

// polled transfer, words are read from or written to the data FIFO
static bool DSpico_Transfer(u64 cmd, u32 flags, void* buffer, u32 words, bool write) {
    u8* data = (u8*) buffer;
    u32* data32 = (u32*) buffer;
    bool aligned = !(((u32) buffer) & 3);
    u32 done = 0;
    u32 idle = 0;
    u64 idle_begin = 0;
    REG_NTRCARDMCNT = NTRCARD_CR1_ENABLE;
    DSpico_SetCmd(cmd);
    REG_NTRCARDROMCNT = flags | (write ? NTRCARD_WR : 0);
    u32 ctrl;
    do {
        if (probing && !DSpico_CanWait()) return false;
        ctrl = REG_NTRCARDROMCNT;
        if (ctrl & NTRCARD_DATA_READY) {
            if (write) {
                u32 word = 0;
                if (done < words) {
                    if (aligned) word = data32[done];
                    else memcpy(&word, data + (done * 4), 4);
                }
                REG_NTRCARDFIFO = word;
            } else {
                u32 word = REG_NTRCARDFIFO;
                if (done < words) {
                    if (aligned) data32[done] = word;
                    else memcpy(data + (done * 4), &word, 4);
                }
            }
            if (++done > DSPICO_MAX_WORDS) return false;
            idle = 0;
        } else {
            if (!DSpico_CartPresent()) return false;
            // reading the timer on every pass would slow transfers down
            if (!(++idle & 0xFF)) {
                if (idle == 0x100) idle_begin = timer_start();
                else if (timer_ticks(idle_begin) >= DSPICO_STALL_TICKS) return false;
            }
        }
    } while (ctrl & NTRCARD_BUSY);
    return done >= words;
}

static bool DSpico_RequestRead(u32 sector) {
    return DSpico_Transfer(0xE300000000000000ull | sector,
        DSpico_Flags(DSPICO_LEN_0, 0, 0, true), NULL, 0, false);
}

static bool DSpico_PollReady(void) {
    u32 result = 0;
    u64 wait_begin = 0;
    while (true) {
        if (probing && !DSpico_CanWait()) return false;
        if (!DSpico_Transfer(0xE400000000000000ull,
            DSpico_Flags(DSPICO_LEN_4, 4, 0, true), &result, 1, false)) return false;
        if (result == 1) return true;
        if (!DSpico_CartPresent()) return false;
        if (!wait_begin) wait_begin = timer_start();
        else if (timer_ticks(wait_begin) >= DSPICO_STALL_TICKS) return false;
    }
}

static bool DSpico_GetData(void* buffer) {
    return DSpico_Transfer(0xE500000000000000ull,
        DSpico_Flags(DSPICO_LEN_512, 4, 0, false), buffer, 128, false);
}

static bool DSpico_SendWrite(const void* buffer, u32 sector, bool first, bool last) {
    u64 cmd = 0xF6E10D9800000000ull | ((first ? 1ull : 0ull) << 33) |
        ((last ? 1ull : 0ull) << 32) | sector;
    return DSpico_Transfer(cmd, DSpico_Flags(DSPICO_LEN_512, 8, 0, true),
        (void*) buffer, 128, true);
}

bool DSpico_CheckCart(const u8* header, u32 cart_id) {
    if (memcmp(header + 0x0C, "DSPI", 4) == 0) return true;
    // development carts use NTRJ too, only the card ID tells them apart
    // bit 30 is set when the DSpico serves a DSi ROM
    return (memcmp(header + 0x0C, "NTRJ", 4) == 0) && ((cart_id & ~0x40000000u) == 0x800000C2);
}

// the DSpico has no command for the SD size, so it is derived from the partition table
static u64 DSpico_DetectSize(const u8* sector0) {
    if ((sector0[0x1FE] != 0x55) || (sector0[0x1FF] != 0xAA)) return 0;
    // FAT volume without a partition table, checked first like FatFs does
    if (((sector0[0] == 0xE9) || (sector0[0] == 0xEB) || (sector0[0] == 0xE8)) &&
        ((memcmp(sector0 + 0x36, "FAT", 3) == 0) || (memcmp(sector0 + 0x52, "FAT32", 5) == 0))) {
        if (getle16(sector0 + 0x0B) != 0x200) return 0; // only 512 byte sectors
        u32 total = getle16(sector0 + 0x13);
        if (!total) total = getle32(sector0 + 0x20);
        return (u64) total * 0x200;
    }
    u64 size = 0;
    // MBR partition table
    for (u32 i = 0; i < 4; i++) {
        const u8* p = sector0 + 0x1BE + (i * 16);
        if (((p[0] != 0x00) && (p[0] != 0x80)) || !p[4]) continue; // type must be set
        if (p[4] == 0xEE) continue; // GPT is not supported
        u64 start = getle32(p + 8);
        u64 count = getle32(p + 12);
        if (count && ((start + count) > size)) size = start + count;
    }
    return size * 0x200;
}

static bool DSpico_Probe(bool same_card) {
    // disable the KEY2 scrambler
    if (!DSpico_Transfer(0xFC00000000000000ull,
        DSpico_Flags(DSPICO_LEN_0, 0, 24, false), NULL, 0, false)) return false;
    if (!DSpico_WaitBusy()) return false;

    // zero seeds, the scrambler now passes data through unchanged
    REG_NTRCARDROMCNT = 0;
    REG_NTRCARDSEEDX_L = 0;
    REG_NTRCARDSEEDY_L = 0;
    REG_NTRCARDSEEDX_H = 0;
    REG_NTRCARDSEEDY_H = 0;
    REG_NTRCARDROMCNT = NTRCARD_nRESET | NTRCARD_SEC_SEED | NTRCARD_SEC_EN | NTRCARD_SEC_DAT;
    if (!DSpico_WaitBusy()) return false;

    // probe: a DSpico serves a valid MBR or FAT boot sector at sector 0
    u8 ALIGN(32) sector0[0x200];
    int probe_res = DSpico_ReadSectors(sector0, 0, 1);
    if (probe_res != 0) return false;
    u32 crc = crc32_calculate(~0u, sector0, sizeof(sector0));
    if (same_card && (crc != sd_crc)) return false;
    sd_crc = crc;
    sd_size = DSpico_DetectSize(sector0);
    if (!sd_size) return false;
    sd_ready = true;
    return true;
}

bool DSpico_Enter(u32 settle_ms, bool same_card) {
    sd_size = 0;
    sd_ready = false;
    sd_dirty = true;

    wait_msec(settle_ms);
    probe_begin = timer_start();
    probing = true;
    bool ready = DSpico_Probe(same_card);
    probing = false;
    return ready;
}

void DSpico_Reset(void) {
    sd_dirty = sd_ready = false;
}

bool DSpico_IsReady(void) {
    return sd_ready;
}

bool DSpico_IsDirty(void) {
    return sd_dirty;
}

u64 DSpico_GetSdSize(void) {
    return sd_size;
}

// after an aborted transfer another SD command can crash the cart, only a new cart init recovers it
static int DSpico_EndTransfer(bool success) {
    if (success) return 0;
    sd_ready = false;
    sd_size = 0;
    return -1;
}

static bool DSpico_DoRead(u8* ptr, u32 sector, u32 count) {
    if (!DSpico_RequestRead(sector)) return false;
    for (u32 i = 0; i < count; i++) {
        if (!DSpico_PollReady() || !DSpico_GetData(ptr + (i * 0x200))) return false;
    }
    // return the card to its idle state
    return DSpico_PollReady();
}

static bool DSpico_DoWrite(const u8* ptr, u32 sector, u32 count) {
    if (count == 1) {
        if (!DSpico_SendWrite(ptr, sector, true, true)) return false;
    } else {
        if (!DSpico_SendWrite(ptr, sector, true, false)) return false;
        for (u32 i = 1; i < count - 1; i++) {
            if (!DSpico_SendWrite(ptr + (i * 0x200), sector + i, false, false)) return false;
            if (!DSpico_PollReady()) return false;
        }
        if (!DSpico_SendWrite(ptr + ((count - 1) * 0x200), sector + count - 1, false, true)) return false;
        if (!DSpico_PollReady()) return false;
    }
    return DSpico_PollReady();
}

int DSpico_ReadSectors(void* buffer, u32 sector, u32 count) {
    return DSpico_EndTransfer(!count || DSpico_DoRead((u8*) buffer, sector, count));
}

int DSpico_WriteSectors(const void* buffer, u32 sector, u32 count) {
    return DSpico_EndTransfer(!count || DSpico_DoWrite((const u8*) buffer, sector, count));
}
