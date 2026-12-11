/* Insert Coin NFC probe (Switch).
 *
 * A one-off test: can the Switch's NFC reader (right Joy-Con or Pro
 * Controller) talk to a Coinkite card (SATSCARD / TAPSIGNER)? Those cards
 * speak ISO 14443-4 (ISO-DEP) with APDUs; the Switch's nfc:user service has
 * SendCommandByPassThrough [4.0.0+], whose framing isn't documented. So this
 * tries the card's first two commands several ways and shows what comes back:
 *
 *   SELECT  00 A4 04 00 0F "\xF0CoinkiteCARDv1"   (the card answers 90 00 + CBOR)
 *   STATUS  00 CB 00 00 0E  CBOR {"cmd": "status"}
 *
 *   A  bare APDU (the reader does the ISO-DEP blocks itself)
 *   B  RATS (E0 50) first, then I-blocks (PCB 02/03 + APDU)
 *   C  I-blocks without RATS
 *
 * Read only: nothing is written to the card, and no code (CVC) is sent.
 * Everything is shown on screen and saved to sdmc:/switch/InsertCoin/nfcprobe.log.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <switch.h>

static FILE *logf;

static void out(const char *fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    vprintf(fmt, a);
    va_end(a);
    if (logf) {
        va_start(a, fmt);
        vfprintf(logf, fmt, a);
        va_end(a);
        fflush(logf);
    }
    consoleUpdate(NULL);
}

static void hexline(const char *label, const u8 *b, size_t n)
{
    out("%s (%zu):", label, n);
    for (size_t i = 0; i < n && i < 96; i++) out("%s%02X", i % 16 ? " " : "\n   ", b[i]);
    if (n > 96) out(" ...");
    out("\n");
    /* the readable bits of a CBOR reply: keys like proto, ver, birth, slots */
    if (n) {
        out("   text: ");
        for (size_t i = 0; i < n && i < 96; i++) out("%c", b[i] >= 0x20 && b[i] < 0x7F ? b[i] : '.');
        out("\n");
    }
}

static const u8 AID[15] = { 0xF0, 'C', 'o', 'i', 'n', 'k', 'i', 't', 'e', 'C', 'A', 'R', 'D', 'v', '1' };
/* CBOR {"cmd": "status"}: map(1), text(3) "cmd", text(6) "status" */
static const u8 STATUS_CBOR[] = { 0xA1, 0x63, 'c', 'm', 'd', 0x66, 's', 't', 'a', 't', 'u', 's' };

static size_t apdu_select(u8 *b)
{
    b[0] = 0x00; b[1] = 0xA4; b[2] = 0x04; b[3] = 0x00; b[4] = sizeof(AID);
    memcpy(b + 5, AID, sizeof(AID));
    return 5 + sizeof(AID);
}

static size_t apdu_status(u8 *b)
{
    b[0] = 0x00; b[1] = 0xCB; b[2] = 0x00; b[3] = 0x00; b[4] = sizeof(STATUS_CBOR);
    memcpy(b + 5, STATUS_CBOR, sizeof(STATUS_CBOR));
    return 5 + sizeof(STATUS_CBOR);
}

/* one exchange; 1 if the reply ends in 90 00 */
static int xfer(const NfcDeviceHandle *h, const char *what, const u8 *cmd, size_t n)
{
    u8 reply[512];
    u64 got = 0;
    Result rc;
    hexline(what, cmd, n);
    rc = nfcSendCommandByPassThrough(h, 2000000000ULL, cmd, n, reply, sizeof(reply), &got);
    if (R_FAILED(rc)) {
        out("   -> failed: 0x%X (module %u, error %u)\n", rc, R_MODULE(rc), R_DESCRIPTION(rc));
        return 0;
    }
    hexline("   <- reply", reply, (size_t)got);
    return got >= 2 && reply[got - 2] == 0x90 && reply[got - 1] == 0x00;
}

static int try_bare(const NfcDeviceHandle *h)
{
    u8 b[64];
    int ok;
    out("\n== A: bare APDUs ==\n");
    ok = xfer(h, "SELECT", b, apdu_select(b));
    if (ok) ok = xfer(h, "STATUS", b, apdu_status(b));
    return ok;
}

static int try_blocks(const NfcDeviceHandle *h, int rats)
{
    u8 b[64];
    int ok = 1;
    out(rats ? "\n== B: RATS, then I-blocks ==\n" : "\n== C: I-blocks, no RATS ==\n");
    if (rats) {
        const u8 r[2] = { 0xE0, 0x50 };
        xfer(h, "RATS", r, 2);
    }
    b[0] = 0x02;
    ok = xfer(h, "I-block SELECT", b, 1 + apdu_select(b + 1));
    b[0] = 0x03;
    if (ok) ok = xfer(h, "I-block STATUS", b, 1 + apdu_status(b + 1));
    return ok;
}

static const char *tag_type_name(u32 t)
{
    switch (t) {
    case NfcTagType_Type1:  return "Type 1";
    case NfcTagType_Type2:  return "Type 2 (NTAG, amiibo)";
    case NfcTagType_Type3:  return "Type 3 (FeliCa)";
    case NfcTagType_Type4A: return "Type 4A (ISO-DEP: what Coinkite cards are)";
    case NfcTagType_Type4B: return "Type 4B";
    case NfcTagType_Type5:  return "Type 5";
    case NfcTagType_Mifare: return "Mifare";
    default:                return "unknown";
    }
}

int main(void)
{
    PadState pad;
    NfcDeviceHandle dev[4];
    s32 ndev = 0;
    Result rc;
    int stage = 0;          /* 0 waiting, 1 tag tried */

    consoleInit(NULL);
    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    mkdir("sdmc:/switch/InsertCoin", 0777);
    logf = fopen("sdmc:/switch/InsertCoin/nfcprobe.log", "w");

    out("Insert Coin NFC probe\n");
    out("Can this Switch talk to a Coinkite card (SATSCARD / TAPSIGNER)?\n");
    out("Read only: nothing is written to the card.\n\n");

    rc = nfcInitialize(NfcServiceType_User);
    if (R_FAILED(rc)) {
        out("nfcInitialize failed: 0x%X\n", rc);
    } else {
        bool on = true;
        Result er = nfcIsNfcEnabled(&on);
        out("NFC switched on: %s\n", R_FAILED(er) ? "unknown" : on ? "yes" : "NO");
        if (R_SUCCEEDED(er) && !on)
            out("  NFC is off. Airplane mode turns it off: turn airplane mode\n"
                "  off (System Settings, or hold HOME), then start this again.\n");
        /* the controller can take a moment to register its reader: ask for
         * up to 3 seconds before giving up */
        for (int i = 0; i < 30; i++) {
            rc = nfcListDevices(&ndev, dev, 4);
            if (R_SUCCEEDED(rc) && ndev > 0) break;
            svcSleepThread(100000000ULL);
        }
    }
    if (R_SUCCEEDED(rc) && ndev > 0) {
        u32 npad = 0;
        nfcGetNpadId(&dev[0], &npad);
        out("NFC reader found (%d; controller %u%s).\n", ndev, npad, npad == 0x20 ? ": the console itself" : "");
        rc = nfcStartDetection(&dev[0], NfcProtocol_All);
        if (R_FAILED(rc)) out("StartDetection failed: 0x%X (error %u)\n", rc, R_DESCRIPTION(rc));
        else out("\nHold the card flat over the right stick (Switch Lite: the\nright stick itself; Joy-Con: its stick; Pro Controller: the logo)\nand keep it still.\n\n");
    } else if (R_SUCCEEDED(rc)) {
        out("No NFC reader: on a Switch, attach the right Joy-Con or use a\nPro Controller, then start again.\n");
    } else {
        out("ListDevices failed: 0x%X (module %u, error %u)\n", rc, R_MODULE(rc), R_DESCRIPTION(rc));
        if (R_MODULE(rc) == 127 && R_DESCRIPTION(rc) == 80)
            out("  Error 80 means NFC is turned off: check airplane mode.\n");
        out("  If you started the Homebrew Menu from the Album, start it from\n"
            "  a game instead (hold R while launching a game): from the Album\n"
            "  homebrew may not be allowed to use NFC.\n");
    }
    out("+ to quit.\n");

    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        if (ndev > 0 && stage == 0) {
            NfcDeviceState st;
            if (R_SUCCEEDED(nfcGetDeviceState(&dev[0], &st)) && st == NfcDeviceState_TagFound) {
                NfcTagInfo ti;
                int a = 0, b = 0, c = 0;
                stage = 1;
                memset(&ti, 0, sizeof(ti));
                out("\nCard found.\n");
                if (R_SUCCEEDED(nfcGetTagInfo(&dev[0], &ti))) {
                    hexline("UID", ti.uid.uid, ti.uid.uid_length > 10 ? 10 : ti.uid.uid_length);
                    out("Protocol 0x%X, tag type 0x%X: %s\n", ti.protocol, ti.tag_type, tag_type_name(ti.tag_type));
                }
                rc = nfcKeepPassThroughSession(&dev[0]);
                out("KeepPassThroughSession: %s (0x%X)\n", R_SUCCEEDED(rc) ? "ok" : "failed", rc);
                a = try_bare(&dev[0]);
                if (!a) b = try_blocks(&dev[0], 1);
                if (!a && !b) c = try_blocks(&dev[0], 0);
                nfcReleasePassThroughSession(&dev[0]);
                out("\n== RESULT ==\n");
                if (a || b || c)
                    out("The card answered (way %c). Coinkite cards can work on\nthis Switch. Send the log to Claude.\n", a ? 'A' : b ? 'B' : 'C');
                else
                    out("No proper answer. Send the log to Claude: the error\ncodes say where it stopped.\n");
                out("Log: sdmc:/switch/InsertCoin/nfcprobe.log\n+ to quit.\n");
                nfcStopDetection(&dev[0]);
            }
        }
        consoleUpdate(NULL);
    }

    if (ndev > 0) nfcStopDetection(&dev[0]);
    nfcExit();
    if (logf) fclose(logf);
    consoleExit(NULL);
    return 0;
}
