#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/types.h>
#include <sys/stat.h>

#include "axaCardReader.h"
#include "config.h"

/* Player IC card reader of Quiz Answer x Answer. Serial protocol: the game writes the command
 * byte followed by its parameters (one write() per byte, no framing, no checksum) and the reader
 * answers with a status byte (0x0a ack, 0x0b REQ2, 0x2b READ2, 0x8b/0x4b/0xab pointer ops) + data. */

static uint8_t cmd[16];
static int cmdLen = 0;
static uint8_t rx[512];
static int rxHead = 0, rxTail = 0;

/* address space seen by the reader: blocks of 8 bytes, 8 system blocks (card id string "BMS 0000" at 0x10) followed by 0x7c0 bytes of game data */
#define CARD_SIZE (64 + 0x7c0)
static uint8_t card[CARD_SIZE];
static int cardLoaded = 0;
static int halted = 0; /* card was put to sleep with HALT2, it no longer answers REQ2 */
static unsigned ptr = 0; /* write pointer in 8 byte units */

static void cardLoad(void)
{
    if (cardLoaded)
        return;
    cardLoaded = 1;
    FILE *f = fopen(getConfig()->cardFile1, "rb");
    if (f && fread(card, 1, CARD_SIZE, f) == CARD_SIZE)
    {
        fclose(f);
        return;
    }
    if (f)
        fclose(f);
    /* blank card: all 0xff except the id string the game checks */
    memset(card, 0xff, CARD_SIZE);
    memset(card, 1, 8); /* non zero so the game sees a card it has not cached yet and reads all of it */
    card[8] = 0xc0; /* data length 0x7c0 */
    card[9] = 0x07;
    memcpy(card + 0x10, "BMS 0000", 8);
}

static void cardSave(void)
{
    FILE *f = fopen(getConfig()->cardFile1, "wb");
    if (f)
    {
        fwrite(card, 1, CARD_SIZE, f);
        fclose(f);
    }
}

static void reply(const uint8_t *data, int n)
{
    for (int i = 0; i < n; i++)
        rx[rxTail++ % sizeof(rx)] = data[i];
}

/* Number of bytes the command needs (including the command byte), 0 if unknown */
static int cmdSize(uint8_t c)
{
    switch (c)
    {
    case 0xf7: case 0x38: case 0x28: case 0x48: case 0x88: case 0x4d: case 0xed:
        return 1;
    case 0x58: case 0xb8:
        return 2;
    case 0x68: case 0x0d: case 0x8d: case 0x6d:
        return 3;
    case 0xad:
        return 5;
    case 0x2d: case 0xcd: case 0x1d:
        return 9;
    default:
        return 0;
    }
}

static void handle(void)
{
    uint8_t r[256] = {0x0a};
    if (getenv("AXACARD_LOG"))
    {
        fprintf(stderr, "AXACARD cmd");
        for (int i = 0; i < cmdLen; i++)
            fprintf(stderr, " %02x", cmd[i]);
        fprintf(stderr, "\n");
    }
    if (cmd[0] == 0xf7 || cmd[0] == 0x38 || cmd[0] == 0x28)
        halted = 0;
    switch (cmd[0])
    {
    case 0x48: r[0] = 0x1a; r[1] = 0x40; reply(r, 2); break;
    case 0x58: r[1] = 0; reply(r, 2); break;
    case 0x88: reply(r, 19); break;
    case 0x4d: {
        if (halted)
        {
            r[0] = 0x5a; /* no card answered */
            reply(r, 1);
            break;
        }
        static const uint8_t req2[9] = {0x0b, 0xe0, 0x36, 0x45, 0x23, 0xab, 0x89, 0x67, 0x01};
        reply(req2, 9);
        break;
    }
    case 0x2d: r[0] = 0x8b; reply(r, 1); break;
    case 0xad: halted = 1; r[0] = 0x8b; reply(r, 1); break;
    case 0xed: ptr = 0; r[0] = 0x8b; reply(r, 3); break;
    case 0x8d: ptr = (cmd[1] << 8 | cmd[2]); r[0] = 0x8b; r[1] = cmd[1]; r[2] = cmd[2]; reply(r, 3); break;
    case 0xcd:
        cardLoad();
        if (ptr * 8 + 8 <= CARD_SIZE)
            memcpy(card + ptr * 8, cmd + 1, 8);
        ptr++;
        cardSave();
        r[0] = 0x8b; r[1] = ptr >> 8; r[2] = ptr; reply(r, 3);
        break;
    case 0x6d: r[0] = 0x4b; reply(r, 3); break;
    case 0x0d: {
        cardLoad();
        unsigned off = (cmd[1] << 8 | cmd[2]) * 8;
        r[0] = 0x2b;
        for (int i = 0; i < 128; i++)
            r[1 + i] = off + i < CARD_SIZE ? card[off + i] : 0;
        reply(r, 129);
        break;
    }
    case 0x1d: r[0] = 0xab; reply(r, 9); break;
    default: reply(r, 1); break;
    }
}

size_t axaCardReaderWrite(const void *buf, size_t count)
{
    const uint8_t *b = buf;
    for (size_t i = 0; i < count; i++)
    {
        cmd[cmdLen++] = b[i];
        int need = cmdSize(cmd[0]);
        if (need == 0 || cmdLen >= need)
        {
            handle();
            cmdLen = 0;
        }
    }
    return count;
}

ssize_t axaCardReaderRead(void *buf, size_t count)
{
    uint8_t *o = buf;
    size_t n = 0;
    while (n < count && rxHead < rxTail)
        o[n++] = rx[rxHead++ % sizeof(rx)];
    return n ? (ssize_t)n : -1;
}
