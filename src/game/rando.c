/*
 * Perfect Dark randomizer runtime. See include/game/rando.h for the hooks.
 *
 * The PC port reads each level's setup from the ROM and converts it to native
 * structs when the level loads (port/src/preprocess/filesetup.c), so every
 * change happens here, on the loaded data (the setup sources only feed N64 builds).
 *
 * Rando mode is on when $S/rando/seed.bin exists (written by the launcher /
 * randomizer.generate). PD_RANDO=1 forces it for tests.
 *
 * N64 builds (randomizer/n64/build_base.sh) share this file: the seed is in the
 * ROM (randomizer/n64rom.py puts it there), progress in the cartridge's EEPROM.
 */

#include <ultra64.h>
#include <string.h>
#ifndef PLATFORM_N64
#include <stdlib.h>
#endif
#include "constants.h"
#include "bss.h"
#include "data.h"
#include "types.h"
#include "game/rando.h"
#ifndef PLATFORM_N64
#include "lib/ailist.h"   /* (a test) */
#endif
#include "game/setuputils.h"
#include "game/camera.h"
#include "game/inv.h"
#include "game/lv.h"
#include "game/objectives.h"
#include "game/bondgun.h"
#include "game/game_0b0fd0.h"
#include "game/hudmsg.h"
#include "game/prop.h"
#include "game/propobj.h"
#include "lib/main.h"
#include "lib/memp.h"
#ifndef PLATFORM_N64
#include "game/chraction.h"
#include "game/playermgr.h"
#include "lib/mtx.h"
#include "game/bg.h"
#include "lib/collision.h"
#endif
#include "lib/rng.h"
#include "game/chr.h"
#include "game/chrai.h"
#include "game/stagetable.h"
#include "game/pad.h"
#include "game/mplayer/mplayer.h"
#include "game/player.h"
#include "game/options.h"
#include "game/playerreset.h"
#include "game/stagetable.h"
#include "lib/vi.h"
#include "game/game_1531a0.h"
#include <stdarg.h>

#ifndef PLATFORM_N64
#include <stdio.h>
#include <time.h>
#include "fs.h"
#include "system.h"
#define RLOG(...) sysLogPrintf(LOG_NOTE, "rando: " __VA_ARGS__)
#else
#include "lib/dma.h"
#include "game/pak.h"
void *memset(void *str, s32 c, size_t n);
#define memcmp(a, b, n) bcmp((a), (b), (n))
#define rngRandom() random()
#define snprintf(out, size, ...) sprintf((out), __VA_ARGS__)
static void n64Log(const char *fmt, ...);
static u32 s_romflags;
#define RLOG(...) do { if (s_romflags & ROMFLAG_LOG) n64Log(__VA_ARGS__); } while (0)
#define runLog(...) RLOG(__VA_ARGS__)

/* What randomizer/n64rom.py adds at the end of the ROM (big endian):
 * "PDRN", u32 seed size, u32 ROMFLAG_*, u8 test level, u8 test difficulty,
 * then at 0x40 the seed file, the same bytes as the PC's seed.bin. */
#define RANDO_ROM      0x1ff0000
#define RANDO_ROM_SEED 0x40
#define ROMFLAG_TIMER  1    /* show the run timer */
#define ROMFLAG_LOG    2    /* test ROMs: log to the IS-Viewer port, which emulators print */
#define ROMFLAG_BOOT   4    /* test ROMs: boot into the test level */
#define ROMFLAG_FOUND  8    /* test ROMs: every item found */
#define ROMFLAG_LIST   16   /* test ROMs: the item list is open */

/* fixed room, no heap (n64rom.py refuses bigger seeds) */
#define N64_MAX_ITEMS  256
#define N64_MAX_PLACES 256
#endif

/* ------------------------------------------------------------ seed file */

/* Layout: randomizer/seedfile.py (version 1). */
#define SEED_VERSION     1
#define SEED_HEADER      36
#define SEED_ITEM_BYTES  64
#define SEED_PLACE_BYTES 6

#define RKIND_ITEM       0
#define RKIND_CLEARANCE  1
#define RKIND_LETTER     2
#define RKIND_NEWKEY     3   /* extra locks: arg = the locked stage */

struct randoitem {
	u8 homestage;      /* 0xff: none (clearances, letters) */
	u8 kind;
	u16 homeidx;       /* props cmd index in the home setup, 0xffff: none */
	u8 arg;            /* clearance: stage; letter: index */
	u8 objtype;
	u8 weaponnum;
	u16 extrascale;
	s16 modelnum;
	s16 maxdamage;
	u32 flags, flags2, flags3;
	u32 extra;         /* key: lockbits; ammo crate: ammo type */
	char name[32];
};

struct randoplace {
	u8 stage;
	u8 spottype;       /* objtype the spot holds in the ROM: checked before placing */
	u16 spot;          /* props cmd index of the spot in that stage */
	u16 item;
};

static s32 s_checked;
static s32 s_active;
static s32 s_seedLoaded;
static u8 s_difficulty, s_goal;
static u8 s_start[3];
static s32 s_numitems, s_numplaces;
static struct randoitem *s_items;
static struct randoplace *s_places;
static u32 s_seedlo, s_seedhi, s_seedflags;
static u32 *s_found;          /* one bit per seed item */
static u32 s_beaten;          /* one bit per solo stage index (SOLOSTAGEINDEX_*) */
static u8 s_bonus[4][2];      /* (bonus stage, stage whose completion opens it) */
static s32 s_numbonus;
static u8 s_loadout[4];       /* start weapons (WEAPON_*) */
static s32 s_numloadout;

/* Extra locks (seed section after the mirror mask): a normally open door locked
 * with a bit nothing else in its level uses; its key item, found anywhere, is
 * handed over as a real key (with that bit) whenever you enter the level. */
#define MAX_LOCKS 24
static struct { u8 stage, bit; u16 door, item; } s_locks[MAX_LOCKS];
static s32 s_numlocks;

#define MAX_GIVE 64
static s16 s_giveIdx[MAX_GIVE];   /* props cmd indices handed over when play starts */
static s32 s_numgive;

#define MAX_TRACK 160
static struct defaultobj *s_trackObj[MAX_TRACK];   /* this level's randomized pickups */
static s16 s_trackItem[MAX_TRACK];
static s32 s_numtrack;
#define MAX_SAY 16
static s16 s_say[MAX_SAY];   /* items found, their messages still to come (foundMessage) */
static s32 s_numsay;
extern struct hudmessage *g_HudMessages;
extern s32 g_NumHudMessages;
extern u32 g_NextHudMessageId;
static s32 s_sayId = -1, s_sayItem;   /* the last one sent, until it's on screen */

/* "Announce carried items when a level starts": shown one at a time once play
 * starts. All at once they fill the game's message list, and the intro's
 * subtitles and the last announcements are dropped. */
#define MAX_ANNOUNCE 24
static char s_announce[MAX_ANNOUNCE][56];
static s32 s_numannounce, s_nextannounce;
#define SAY_NOTHING 0x2000   /* instead of an item: this character never had one here */
#define SAY_AGAIN 0x4000   /* with the item: found before, the character who had it hands over nothing */
#define MAX_GIVETAG 16
static s16 s_giveTag[MAX_GIVETAG];   /* the scripts' tags for shuffled items they hand over, */
static s16 s_giveTagItem[MAX_GIVETAG];   /* and which items */
static s32 s_numgivetag;

static void droppedReset(void);
/* seed difficulty byte: 0-2 Agent/SA/PA, 3 LTK, 4 DLTK (Perfect Dark mode on PA objects) */
#define SEEDDIFF_LTK  3
#define SEEDDIFF_DLTK 4
/* Settings in the seed flags (generate.Settings.flags), as in the GoldenEye randomizer. */
#define SETTING_SHOW_HANDOVER 0x0010    /* announce this level's own items handed over at the start */
#define SETTING_NO_GLOW       0x0200    /* keys and gadgets don't glow */
#define SETTING_CARRIER_SAME  0x0400    /* guards carrying an item look like the rest */

static s32 s_numplaced;         /* items in this level */
static s32 s_listPage;          /* the item list: 1-based page, 0 = closed */
static s32 s_objchecks;         /* objective checks since this level loaded */
static u32 s_mirrormask;      /* mirror mode: mirrored levels, one bit per solo stage index */
static s32 soloIndexOfStage(s32 stagenum);
static void mirrorStageStart(s32 stagenum);
static s32 seedMenuDifficulty(void) { return s_difficulty >= SEEDDIFF_LTK ? DIFF_PA : s_difficulty; }
static void pdModeApply(void);
static void inventoryLog(const char *what);
static s32 randoCarries(void);

static s32 found(s32 i) { return i >= 0 && i < s_numitems && (s_found[i >> 5] >> (i & 31)) & 1; }

/* ------------------------------------------------------------ what you carry
 *
 * There is no resupply between levels: health, shield, ammo, weapons and the
 * gun in hand go with you. Weapons and ammo are kept as they change, through
 * death and quitting too; health and shield when a level is completed or left
 * (dying returns you with what you came in with). */
#define CARRY_AMMO    36                       /* ammo types (AMMOTYPE_*, the last is 0x20) */
#define CARRY_GUNS    (WEAPON_PSYCHOSISGUN + 1)   /* guns and throwables; gadgets come from the found items */
#define CARRY_STAGES  21
#define CARRY_WORDS   64                       /* in the save, see carryPack() */

struct carry {
	s32 valid;              /* 0: nothing played yet */
	f32 health, shield;     /* 0-1 */
	u32 weapons[2], duals[2];
	s16 ammo[CARRY_AMMO];
	s8 held[2];             /* right, left */
	u16 best[CARRY_STAGES]; /* best time per solo stage in seconds, 0: not beaten */
};

static struct carry s_carry;
static s32 s_visit = -1;        /* solo stage index of the level being played, -1: none */
static s32 s_died, s_completed;
static s32 s_visitsecs;
static s16 s_entryAmmo[CARRY_AMMO];
static s16 s_findFrom[CARRY_AMMO];   /* ammo just before this frame's finds */
static s32 s_findPending;
static s32 s_snapValid;
static struct carry s_snap;
static s32 s_playerReady;
#ifdef PLATFORM_N64
static s32 s_checkedVisit = -1;
#endif

static const char *const s_stagenames[CARRY_STAGES] = {
	"Defection", "Investigation", "Extraction", "Villa", "Chicago", "G5 Building", "Infiltration", "Rescue",
	"Escape", "Air Base", "Air Force One", "Crash Site", "Pelagic II", "Deep Sea", "Defense", "Attack Ship",
	"Skedar Ruins", "Mr. Blonde's Revenge", "Maian SOS", "WAR!", "The Duel",
};

static s32 bitGet(const u32 *bits, s32 i) { return (bits[i >> 5] >> (i & 31)) & 1; }
static void bitSet(u32 *bits, s32 i) { bits[i >> 5] |= 1u << (i & 31); }

#define SETTING_ARMOR_RESPAWN 0x00100000   /* shields lie there again on every visit */
#define SETTING_JP_ARMOR      0x00200000   /* every shield on every difficulty (Japanese version) */
#define SETTING_JP_AUTOAIM    0x00400000   /* the Japanese version's stronger auto-aim */
#define SETTING_KEEP_AMMO     0x01000000   /* a level not beaten gives back the ammo you came in with */

static u16 rd16(const u8 *p) { return (u16)(p[0] | (p[1] << 8)); }
static u32 rd32(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }

/* ------------------------------------------------------------ save */

/* $S/rando/save-<seed>.bin: "PDRV" u16 version u16 item count, then the found
 * bits (one per seed item, u32 words). Written on every find.
 * 2: + u32 beaten-stage mask after the found bits
 * 3: + u32 run time (ms) + u32 run flags
 * 4: + CARRY_WORDS u32: what you carry (older saves still load: carried things
 *    then start over with two clips for every gun found) */
#define SAVE_VERSION 4

#define RUN_STARTED  1   /* the first mission started: the run timer counts */
#define RUN_FINISHED 2   /* Skedar Ruins beaten: the timer stopped */

static u32 s_runms, s_runflags;
static void visitLeave(void);

/* ------------------------------------------------------------ run timer */

#ifndef PLATFORM_N64
static u64 s_timerBase;   /* clock (us) up to which s_runms is counted */
static s32 s_timerLive;   /* counting in this session */

/* add the time since the last fold to s_runms */
static void timerFold(void)
{
	u64 now, ms;

	if (!s_timerLive) {
		return;
	}
	now = sysGetMicroseconds();
	ms = (now - s_timerBase) / 1000;
	s_runms += (u32)ms;
	s_timerBase += ms * 1000;
}

static void timerStart(void)
{
	s_timerBase = sysGetMicroseconds();
	s_timerLive = 1;
}

static const char *savePath(void)
{
	static char path[96];
	snprintf(path, sizeof(path), "$S/rando/save-%08x%08x-%x.bin", s_seedhi, s_seedlo, s_seedflags);
	return path;
}
#else
#define COUNTS_PER_MS ((u32)(OS_CPU_COUNTER / 1000))
static u32 s_timerBase;   /* osGetCount up to which s_runms is counted: wraps after 91 s, folded every frame */
static s32 s_timerLive;

static void timerFold(void)
{
	if (s_timerLive) {
		u32 ms = (osGetCount() - s_timerBase) / COUNTS_PER_MS;
		s_runms += ms;
		s_timerBase += ms * COUNTS_PER_MS;
	}
}

static void timerStart(void)
{
	s_timerBase = osGetCount();
	s_timerLive = 1;
}
#endif

#ifndef PLATFORM_N64
static void carryPack(u32 *w)
{
	s32 i;

	for (i = 0; i < CARRY_WORDS; i++) {
		w[i] = 0;
	}
	w[0] = (u32)(s_carry.health * 65536.0f + 0.5f);
	w[1] = (u32)(s_carry.shield * 65536.0f + 0.5f);
	for (i = 0; i < 2; i++) {
		w[2 + i] = s_carry.weapons[i];
		w[4 + i] = s_carry.duals[i];
	}
	for (i = 0; i < CARRY_AMMO; i++) {
		w[6 + i] = (u16)s_carry.ammo[i];
	}
	w[42] = (u32)(u8)s_carry.held[0] | ((u32)(u8)s_carry.held[1] << 8) | (s_carry.valid ? 0x80000000u : 0);
	for (i = 0; i < CARRY_STAGES; i++) {
		w[43 + i] = s_carry.best[i];
	}
}

static void carryUnpack(const u32 *w)
{
	s32 i;

	s_carry.valid = (w[42] >> 31) & 1;
	s_carry.health = w[0] / 65536.0f;
	s_carry.shield = w[1] / 65536.0f;
	for (i = 0; i < 2; i++) {
		s_carry.weapons[i] = w[2 + i];
		s_carry.duals[i] = w[4 + i];
	}
	for (i = 0; i < CARRY_AMMO; i++) {
		s_carry.ammo[i] = (s16)w[6 + i];
	}
	s_carry.held[0] = (s8)(w[42] & 0xff);
	s_carry.held[1] = (s8)((w[42] >> 8) & 0xff);
	for (i = 0; i < CARRY_STAGES; i++) {
		s_carry.best[i] = (u16)w[43 + i];
	}
}

static void saveLoad(void)
{
	u32 size = 0;
	u8 *buf = fsFileLoad(savePath(), &size);
	s32 i, words = (s_numitems + 31) / 32;

	if (!buf) {
		RLOG("no save yet for this seed");
		return;
	}

	if (size >= 12 + words * 4 && memcmp(buf, "PDRV", 4) == 0
			&& rd16(buf + 4) >= 2 && rd16(buf + 4) <= SAVE_VERSION && rd16(buf + 6) == s_numitems) {
		for (i = 0; i < words; i++) {
			s_found[i] = rd32(buf + 8 + i * 4);
		}
		s_beaten = rd32(buf + 8 + words * 4);
		if (rd16(buf + 4) >= 3 && size >= 20 + words * 4) {
			s_runms = rd32(buf + 12 + words * 4);
			s_runflags = rd32(buf + 16 + words * 4);
		}
		if (rd16(buf + 4) >= 4 && size >= 20 + words * 4 + CARRY_WORDS * 4) {
			u32 w[CARRY_WORDS];
			for (i = 0; i < CARRY_WORDS; i++) {
				w[i] = rd32(buf + 20 + words * 4 + i * 4);
			}
			carryUnpack(w);
		}
		RLOG("save loaded (run %d s%s)", (s32)(s_runms / 1000),
				(s_runflags & RUN_FINISHED) ? ", finished" : (s_runflags & RUN_STARTED) ? "" : ", not started");
	} else {
		RLOG("save doesn't match this seed - ignored");
	}

	free(buf);
}

static void saveWrite(void)
{
	FILE *f;
	u32 carried[CARRY_WORDS];
	s32 i, words = (s_numitems + 31) / 32;
	u8 hdr[8] = { 'P', 'D', 'R', 'V', SAVE_VERSION, 0, (u8)s_numitems, (u8)(s_numitems >> 8) };

	timerFold();
	fsCreateDir("$S/rando");
	f = fsFileOpenWrite(savePath());
	if (!f) {
		RLOG("can't write the save!");
		return;
	}
	fwrite(hdr, 1, 8, f);
	carryPack(carried);
	for (i = 0; i < words + 3 + CARRY_WORDS; i++) {
		u32 v = i < words ? s_found[i] : i == words ? s_beaten : i == words + 1 ? s_runms
				: i == words + 2 ? s_runflags : carried[i - words - 3];
		u8 w[4] = { (u8)v, (u8)(v >> 8), (u8)(v >> 16), (u8)(v >> 24) };
		fwrite(w, 1, 4, f);
	}
	fclose(f);
}

/* closing the game: the level is left, and the time counted since the last save write is kept */
static void saveAtExit(void)
{
	if (s_visit >= 0) {
		visitLeave();
	} else if (s_timerLive) {
		saveWrite();
	}
}
#else
/* The last 256 bytes of the cartridge's 16K EEPROM: the game's own files end
 * before them (pak.c makes fewer multiplayer ones in this build). One run at a
 * time: another seed's ROM on the same save starts over.
 *
 * 0 magic | 1-3 seed, flags | 4 run time | 5 run flags and beaten levels |
 * 6-13 found | 14 health, shield | 15 gun in hand, valid | 16-19 weapons, duals |
 * 20-37 ammo | 38-48 best times. 8 bytes are written at a time, each as a whole:
 * a console switched off in between leaves a usable save. */
#define EEP_BLOCK  224
#define EEP_WORDS  50
#define EEP_MAGIC  0x50445231   /* "PDR1" */
#define EEP_TIMER  4            /* the word with the run time */

static u32 s_eep[EEP_WORDS] __attribute__((aligned(16)));      /* what the EEPROM holds */
static s32 s_eepOk = -1;

extern u32 g_PakHasEeprom;
void pakProbeEeprom(void);
PakErr1 pakReadEeprom(u8 address, u8 *buffer, u32 len);
PakErr1 pakWriteEeprom(u8 address, u8 *buffer, u32 len);

static s32 eepReady(void)
{
	if (s_eepOk < 0) {
		pakProbeEeprom();
		s_eepOk = g_PakHasEeprom ? 1 : 0;
		RLOG("16K EEPROM: %s", s_eepOk ? "yes" : "NO");
	}
	return s_eepOk;
}

static void eepPack(u32 *w)
{
	s32 i;

	for (i = 0; i < EEP_WORDS; i++) {
		w[i] = 0;
	}
	w[0] = EEP_MAGIC;
	w[1] = s_seedhi;
	w[2] = s_seedlo;
	w[3] = s_seedflags;
	w[4] = s_runms;
	w[5] = (s_runflags << 24) | s_beaten;
	for (i = 0; i < (s_numitems + 31) / 32; i++) {
		w[6 + i] = s_found[i];
	}
	w[14] = ((u32)(s_carry.health * 65535.0f + 0.5f) << 16) | (u32)(s_carry.shield * 65535.0f + 0.5f);
	w[15] = ((u32)(u8)s_carry.held[0] << 24) | ((u32)(u8)s_carry.held[1] << 16) | (s_carry.valid ? 1 : 0);
	for (i = 0; i < 2; i++) {
		w[16 + i] = s_carry.weapons[i];
		w[18 + i] = s_carry.duals[i];
	}
	for (i = 0; i < CARRY_AMMO; i++) {
		w[20 + i / 2] |= (u32)(u16)s_carry.ammo[i] << (i & 1 ? 0 : 16);
	}
	for (i = 0; i < CARRY_STAGES; i++) {
		w[38 + i / 2] |= (u32)s_carry.best[i] << (i & 1 ? 0 : 16);
	}
}

/* A new seed's save, all of it at once (0.4 s): the old one is void first and
 * the magic comes last, so switched off halfway there's no save, not a broken one. */
static void eepNewRun(void)
{
	s32 i;

	s_eep[0] = s_eep[1] = 0;
	pakWriteEeprom(EEP_BLOCK, (u8 *)s_eep, 8);
	eepPack(s_eep);
	for (i = EEP_WORDS / 2 - 1; i >= 0; i--) {
		pakWriteEeprom(EEP_BLOCK + i, (u8 *)&s_eep[i * 2], 8);
	}
}

static void saveLoad(void)
{
	s32 i;

	if (!eepReady()) {
		return;
	}
	pakReadEeprom(EEP_BLOCK, (u8 *)s_eep, sizeof(s_eep));
	if (s_eep[0] != EEP_MAGIC || s_eep[1] != s_seedhi || s_eep[2] != s_seedlo || s_eep[3] != s_seedflags) {
		RLOG("no save yet for this seed");
		eepNewRun();
		return;
	}
	s_runms = s_eep[4];
	s_runflags = s_eep[5] >> 24;
	s_beaten = s_eep[5] & 0xffffff;
	for (i = 0; i < (s_numitems + 31) / 32; i++) {
		s_found[i] = s_eep[6 + i];
	}
	s_carry.health = (s_eep[14] >> 16) / 65535.0f;
	s_carry.shield = (s_eep[14] & 0xffff) / 65535.0f;
	s_carry.held[0] = (s8)(s_eep[15] >> 24);
	s_carry.held[1] = (s8)((s_eep[15] >> 16) & 0xff);
	s_carry.valid = s_eep[15] & 1;
	for (i = 0; i < 2; i++) {
		s_carry.weapons[i] = s_eep[16 + i];
		s_carry.duals[i] = s_eep[18 + i];
	}
	for (i = 0; i < CARRY_AMMO; i++) {
		s_carry.ammo[i] = (s16)(s_eep[20 + i / 2] >> (i & 1 ? 0 : 16));
	}
	for (i = 0; i < CARRY_STAGES; i++) {
		s_carry.best[i] = (u16)(s_eep[38 + i / 2] >> (i & 1 ? 0 : 16));
	}
	RLOG("save loaded (run %d s)", (s32)(s_runms / 1000));
}

static s32 s_saveFailed;   /* the last save didn't go through whole */

/* Writes the changed blocks (each stalls about 15 ms), the last one first: ammo
 * and guns are in the chip before the items they came with count as found.
 * Switched off at any point, an item is at worst still there to be found
 * again, never gone without its gun. */
static void saveWrite(void)
{
	static u32 w[EEP_WORDS];
	s32 i, tries;

	if (!s_seedLoaded || !eepReady()) {
		return;
	}
	timerFold();
	eepPack(w);
	s_saveFailed = 0;
	for (i = EEP_WORDS / 2 - 1; i >= 0; i--) {
		if (w[i * 2] != s_eep[i * 2] || w[i * 2 + 1] != s_eep[i * 2 + 1]) {
			for (tries = 0; tries < 3; tries++) {
				if (pakWriteEeprom(EEP_BLOCK + i, (u8 *)&w[i * 2], 8) == PAK_ERR1_OK) {
					break;
				}
			}
			if (tries == 3) {
				s_saveFailed = 1;   /* the order matters: the next save goes on from here */
				return;
			}
			s_eep[i * 2] = w[i * 2];
			s_eep[i * 2 + 1] = w[i * 2 + 1];
		}
	}
}

/* Every frame. A write stops the game (fights and pickups lagged), so nothing is
 * written in play: only here, once, when the game is paused, and when the level
 * is left. Switched off before that, the finds are undone along with the guns
 * and ammo that came with them. */
static void saveTick(void)
{
	static s32 waspaused, frames;
	s32 paused = s_visit >= 0 && s_playerReady && lvIsPaused();

	if (s_runflags & RUN_STARTED) {
		timerFold();
	}
	if (paused && !waspaused) {
		saveWrite();
	} else if ((paused || s_visit < 0) && ++frames % 20 == 0
			&& (s_saveFailed || s_runms / 1000 >= s_eep[EEP_TIMER] / 1000 + 30)) {
		saveWrite();   /* again, or the time that ran on in the menus */
	}
	waspaused = paused;
}

/* ROM bytes `off`.. of the randomizer's part */
static const u8 *romBytes(u32 off, u32 len)
{
	static u8 buf[256] __attribute__((aligned(16)));

	return dmaExecWithAutoAlign(buf, RANDO_ROM + off, len);
}

/* the IS-Viewer port: emulators print it, a cartridge ignores it */
#define N64_IO(addr) (*(volatile u32 *)(0xa0000000 | (addr)))
#define PI_WAIT()    while (N64_IO(0x04600010) & 3)

int _Printf(char *(*prout)(char *, const char *, size_t), char *arg, const char *fmt, va_list args);
static char *s_logEnd;

static char *logOut(char *dst, const char *src, size_t n)
{
	while (n-- > 0 && dst < s_logEnd) {
		*dst++ = *src++;
	}
	return dst;
}

static void n64Log(const char *fmt, ...)
{
	static char line[256];
	va_list ap;
	s32 i, n;

	s_logEnd = line + sizeof(line) - 8;
	va_start(ap, fmt);
	n = _Printf(logOut, line, fmt, ap);
	va_end(ap);
	if (n > (s32)sizeof(line) - 8) {
		n = sizeof(line) - 8;
	}
	line[n++] = '\n';
	for (i = 0; i < n; i += 4) {
		PI_WAIT();
		N64_IO(0x13ff0020 + i) = ((u32)(u8)line[i] << 24) | ((u32)(u8)line[i + 1] << 16)
			| ((u32)(u8)line[i + 2] << 8) | (u8)line[i + 3];
	}
	PI_WAIT();
	N64_IO(0x13ff0014) = 0x10000;   /* Mupen64Plus 2.6 only rewinds its line buffer on an overflow */
	PI_WAIT();
	N64_IO(0x13ff0014) = n;
}
#endif

/* ------------------------------------------------------------ progress log */

/* $S/rando/log-<seed>.txt, one per seed: what the launcher's Stats window reads
 * (randomizer/stats.py). Same lines as the GoldenEye randomizer's. */
#ifndef PLATFORM_N64
static void runLog(const char *fmt, ...)
{
	static FILE *f;
	static s32 tried;
	char line[512], stamp[32];
	time_t now = time(NULL);
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	sysLogPrintf(LOG_NOTE, "rando: %s", line);
	if (!s_seedLoaded) {
		return;
	}
	if (!f && !tried) {
		char path[96];
		tried = 1;
		snprintf(path, sizeof(path), "$S/rando/log-%08x%08x-%x.txt", s_seedhi, s_seedlo, s_seedflags);
		f = fopen(fsFullPath(path), "a");
	}
	if (f) {
		strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", localtime(&now));
		fprintf(f, "%s  %s\n", stamp, line);
		fflush(f);
	}
}
#endif

static s32 runSeconds(void)
{
	timerFold();
	return (s32)(s_runms / 1000);
}

/* The seed file: `seedBytes(off, len)` points at len of its bytes (until the
 * next call), seedOpen returns its size (0: none). */
#ifndef PLATFORM_N64
static u8 *s_seedfile;

static u32 seedOpen(void)
{
	u32 size = 0;
	s_seedfile = fsFileLoad("$S/rando/seed.bin", &size);
	return s_seedfile ? size : 0;
}

static const u8 *seedBytes(u32 off, u32 len) { return s_seedfile + off; }
static void seedClose(void) { free(s_seedfile); }

static s32 seedRoom(void)
{
	s_items = calloc(s_numitems ? s_numitems : 1, sizeof(*s_items));
	s_places = calloc(s_numplaces ? s_numplaces : 1, sizeof(*s_places));
	s_found = calloc((s_numitems + 31) / 32 + 1, sizeof(u32));
	return 1;
}
#else
static u32 seedOpen(void)
{
	const u8 *p = romBytes(0, 0x20);

	if (p[0] != 'P' || p[1] != 'D' || p[2] != 'R' || p[3] != 'N') {
		return 0;
	}
	s_romflags = ((const u32 *)p)[2];
	return ((const u32 *)p)[1];
}

static const u8 *seedBytes(u32 off, u32 len) { return romBytes(RANDO_ROM_SEED + off, len); }
static void seedClose(void) { }

static s32 seedRoom(void)
{
	static struct randoitem items[N64_MAX_ITEMS];
	static struct randoplace places[N64_MAX_PLACES];
	static u32 foundbits[N64_MAX_ITEMS / 32 + 1];

	s_items = items;
	s_places = places;
	s_found = foundbits;
	return s_numitems <= N64_MAX_ITEMS && s_numplaces <= N64_MAX_PLACES;
}
#endif

static void seedLoad(void)
{
	u32 size = seedOpen();
	const u8 *p;
	u32 tail;
	s32 i;

	if (!size) {
		return;
	}

	p = seedBytes(0, SEED_HEADER);
	if (size < SEED_HEADER || memcmp(p, "PDRS", 4) != 0 || rd16(p + 4) != SEED_VERSION) {
		RLOG("the seed is not a version %d seed - ignored", SEED_VERSION);
		seedClose();
		return;
	}

	s_difficulty = p[6];
	s_goal = p[7];
	s_seedflags = rd32(p + 8);
	s_seedlo = rd32(p + 12);
	s_seedhi = rd32(p + 16);
	memcpy(s_start, p + 20, 3);
	s_numbonus = p[23] > 4 ? 4 : p[23];
	for (i = 0; i < s_numbonus; i++) {
		s_bonus[i][0] = p[24 + i * 2];
		s_bonus[i][1] = p[25 + i * 2];
	}
	s_numitems = rd16(p + 32);
	s_numplaces = rd16(p + 34);

	if (size < SEED_HEADER + (u32)s_numitems * SEED_ITEM_BYTES + (u32)s_numplaces * SEED_PLACE_BYTES || !seedRoom()) {
		RLOG("the seed is cut short or too big - ignored");
		seedClose();
		return;
	}

	for (i = 0; i < s_numitems; i++) {
		struct randoitem *it = &s_items[i];
		p = seedBytes(SEED_HEADER + i * SEED_ITEM_BYTES, SEED_ITEM_BYTES);
		it->homestage = p[0];
		it->kind = p[1];
		it->homeidx = rd16(p + 2);
		it->arg = p[4];
		it->objtype = p[5];
		it->weaponnum = p[6];
		it->extrascale = rd16(p + 8);
		it->modelnum = (s16)rd16(p + 10);
		it->maxdamage = (s16)rd16(p + 12);
		it->flags = rd32(p + 16);
		it->flags2 = rd32(p + 20);
		it->flags3 = rd32(p + 24);
		it->extra = rd32(p + 28);
		memcpy(it->name, p + 32, 31);
		it->name[31] = '\0';
	}

	for (i = 0; i < s_numplaces; i++) {
		p = seedBytes(SEED_HEADER + s_numitems * SEED_ITEM_BYTES + i * SEED_PLACE_BYTES, SEED_PLACE_BYTES);
		s_places[i].stage = p[0];
		s_places[i].spottype = p[1];
		s_places[i].spot = rd16(p + 2);
		s_places[i].item = rd16(p + 4);
	}

	tail = SEED_HEADER + s_numitems * SEED_ITEM_BYTES + s_numplaces * SEED_PLACE_BYTES;
	if (size > tail) {
		p = seedBytes(tail, 5);
		s_numloadout = p[0] > 4 ? 4 : p[0];
		if (size >= tail + 1 + s_numloadout) {
			memcpy(s_loadout, p + 1, s_numloadout);
		} else {
			s_numloadout = 0;
		}
		tail += 1 + s_numloadout;
		if (size >= tail + 4) {
			s_mirrormask = rd32(seedBytes(tail, 4));   /* mirror mode: one bit per solo stage index */
			tail += 4;
		}
		if (size >= tail + 1) {
			s32 n = seedBytes(tail, 1)[0];
			for (i = 0; i < n && i < MAX_LOCKS && size >= tail + 1 + (i + 1) * 6; i++) {
				p = seedBytes(tail + 1 + i * 6, 6);
				s_locks[i].stage = p[0];
				s_locks[i].bit = p[1];
				s_locks[i].door = rd16(p + 2);
				s_locks[i].item = rd16(p + 4);
			}
			s_numlocks = i;
		}
	}

	seedClose();
	s_seedLoaded = 1;
	saveLoad();
#ifdef PLATFORM_N64
	for (i = 0; i < s_numitems && (s_romflags & ROMFLAG_FOUND); i++) {
		s_found[i >> 5] |= 1u << (i & 31);
	}
#endif
	if ((s_runflags & RUN_STARTED) && !(s_runflags & RUN_FINISHED)) {
		timerStart();   /* a run in progress: the game being open counts */
	}
#ifndef PLATFORM_N64
	atexit(saveAtExit);
#endif
	{
		s32 have = 0, beaten = 0;
		for (i = 0; i < s_numitems; i++) {
			have += found(i);
		}
		for (i = 0; i < CARRY_STAGES; i++) {
			beaten += (s_beaten >> i) & 1;
		}
		runLog("=== seed %08x%08x loaded (difficulty %d, %d items). Items found %d, levels beaten %d", s_seedhi, s_seedlo,
				s_difficulty, s_numitems, have, beaten);
	}
}

s32 randoActive(void)
{
	if (!s_checked) {
		s_checked = 1;
		seedLoad();
		s_active = s_seedLoaded;
#ifndef PLATFORM_N64
		{
			const char *force = getenv("PD_RANDO");
			s_active |= force && force[0] == '1';
		}
#endif
		RLOG("%s", s_active ? "on" : "off");
	}
	return s_active;
}

/* The goal: every Skedar letter found (letters goal) or every other level
 * beaten (all goal). Seeds and saves come next; PD_RANDO_GOAL=1 forces it. */
static s32 found(s32 i);
#ifndef PLATFORM_N64
static void unlockDump(void);
#endif

static s32 goalMet(void)
{
	s32 k, letters = 0, have = 0;

#ifndef PLATFORM_N64
	const char *force = getenv("PD_RANDO_GOAL");
	if (force && force[0] == '1') {
		return 1;
	}
#endif

	if (!s_seedLoaded) {
		return 0;
	}

	if (s_goal == 0) {   /* letters */
		for (k = 0; k < s_numitems; k++) {
			if (s_items[k].kind == RKIND_LETTER) {
				letters++;
				have += found(k);
			}
		}
		return letters > 0 && have == letters;
	}

	/* "beat every level": every other solo stage beaten */
	for (k = 0; k <= SOLOSTAGEINDEX_DUEL; k++) {
		if (k > SOLOSTAGEINDEX_SKEDARRUINS && !(s_seedflags & 1)) {
			break;   /* the special missions aren't part of this seed */
		}
		if (k != SOLOSTAGEINDEX_SKEDARRUINS && !(s_beaten & (1u << k))) {
			return 0;
		}
	}
	return 1;
}

/* ------------------------------------------------------------ Skedar Ruins */

/* The double door into the Skedar King's shrine (the only way into room 136):
 * props cmd 211/212, pads 249/250, a one-way pair (keyflags 0x80 + LOCKEDFRONT
 * on one, LOCKEDBACK on the other). Until the goal is met both sides are locked
 * with a key bit nobody holds. */
#define KINGDOOR_CMD1  211
#define KINGDOOR_CMD2  212
#define KINGDOOR_KEY   0x80000000
#define DOORLOCKS      (OBJFLAG2_LOCKEDFRONT | OBJFLAG2_LOCKEDBACK)

static struct doorobj *s_kingdoor[2];
static u32 s_kingKeyflags[2], s_kingFlags2[2];
static s32 s_kingLocked;
static s32 s_givePending;

static void kingDoorsLock(void)
{
	static const u32 cmds[2] = { KINGDOOR_CMD1, KINGDOOR_CMD2 };
	static const s16 pads[2] = { 249, 250 };
	s32 i;

	s_kingLocked = 0;

	for (i = 0; i < 2; i++) {
		struct defaultobj *obj = setupGetObjByCmdIndex(cmds[i]);
		s_kingdoor[i] = NULL;

		if (!obj || obj->type != OBJTYPE_DOOR || obj->pad != pads[i]) {
			RLOG("King door %d not found (cmd %d type %d pad %d) - left alone", i, cmds[i],
				obj ? obj->type : -1, obj ? obj->pad : -1);
			return;
		}

		s_kingdoor[i] = (struct doorobj *)obj;
	}

	for (i = 0; i < 2; i++) {
		s_kingKeyflags[i] = s_kingdoor[i]->keyflags;
		s_kingFlags2[i] = s_kingdoor[i]->base.flags2;
		s_kingdoor[i]->keyflags = KINGDOOR_KEY;
		s_kingdoor[i]->base.flags2 |= DOORLOCKS;
	}

	s_kingLocked = 1;
	RLOG("Skedar King's door locked until the goal is met");
}

static void kingDoorsUnlock(void)
{
	s32 i;

	for (i = 0; i < 2; i++) {
		if (s_kingdoor[i]) {
			s_kingdoor[i]->keyflags = s_kingKeyflags[i];
			s_kingdoor[i]->base.flags2 = (s_kingdoor[i]->base.flags2 & ~DOORLOCKS) | (s_kingFlags2[i] & DOORLOCKS);
		}
	}

	s_kingLocked = 0;
	RLOG("Skedar King's door unlocked");
}

/* Turn off one of a level's background scripts: it is renumbered below 0x1000,
 * so the level never starts it (game_00b820.c starts every id >= 0x1000). */
static s32 scriptOff(s32 id, const char *what)
{
	s32 i;

	for (i = 0; g_StageSetup.ailists && g_StageSetup.ailists[i].list != NULL; i++) {
		if (g_StageSetup.ailists[i].id == id) {
			g_StageSetup.ailists[i].id = 0x0ffe;
			RLOG("script off: %s", what);
			return 1;
		}
	}

	RLOG("script not found: %s", what);
	return 0;
}

#define G5_BACKUPDISK_TAG     0x0c
#define G5_BACKUP_COLLECTED   0x08000000   /* setupdepo.c's stage flags */
#define G5_MEETING_RECORDED   0x10000000

static s32 s_g5Backup;   /* watching for the backup disk (g5BackupTick) */

/* Scripts that punish having an item before the original game could give it to you. */
static void scriptFixes(s32 stagenum)
{
	s_g5Backup = 0;

	switch (stagenum) {
	case STAGE_SKEDARRUINS:
		/* running out of Devastator grenades failed the level */
		scriptOff(0x1024, "Skedar Ruins' grenade-wasted check");
		break;
	case STAGE_RESCUE:
		/* a countdown from the moment you have the lab coat, then the disguise
		 * is uncovered and the objective fails: it ran from the first second
		 * for a coat found in another level */
		scriptOff(0x1009, "Rescue's disguise countdown");
		break;
	case STAGE_G5BUILDING:
		/* having the backup disk ends the infiltration (Agent: the escape doors
		 * blow up, the alarm goes off, the meeting is called off): now only
		 * once the meeting is recorded (g5BackupTick) */
		s_g5Backup = scriptOff(0x100b, "G5's backup disk check");
		break;
	}
}

/* G5's own check for the backup disk, once the meeting is recorded. */
static void g5BackupTick(void)
{
	struct defaultobj *obj;

	if (!s_g5Backup || (g_StageFlags & G5_BACKUP_COLLECTED) || !(g_StageFlags & G5_MEETING_RECORDED)) {
		return;
	}

	obj = objFindByTagId(G5_BACKUPDISK_TAG);

	if (obj && obj->prop && invHasProp(obj->prop)) {
		g_StageFlags |= G5_BACKUP_COLLECTED;
		RLOG("G5: the meeting is recorded and the backup disk is yours");
	}
}

static s32 s_scriptHad;

/* ------------------------------------------------------------ item placement */

#define POSFLAGS  (OBJFLAG_ASSIGNEDTOCHR | OBJFLAG_INSIDEANOTHEROBJ)
#define LIEFLAGS  (OBJFLAG_FALL | OBJFLAG_00000002 | OBJFLAG_UPSIDEDOWN | OBJFLAG_00000008)   /* how it sits on its pad */
#define EXCLFLAGS (OBJFLAG2_EXCLUDE_A | OBJFLAG2_EXCLUDE_SA | OBJFLAG2_EXCLUDE_PA | OBJFLAG2_EXCLUDE_PD)

/* Anywhere-mode spots (placement spottype): the item is added as a new object
 * at the end of the props list instead of replacing one. */
#define SPOT_PAD    0xf0   /* spot = pad number: lying on the floor there */
#define SPOT_INSIDE 0xf1   /* spot = cmd index of a breakable crate/bin/barrel (boxsanity) */
#define SPOT_GUARD  0xf2   /* spot = cmd index of a character: carried, dropped when he dies */

/* Is item k gone from where it was placed? Found items are, except shields when
 * they respawn (they still count as found). */
static s32 gone(s32 k)
{
	return found(k) && !((s_seedflags & SETTING_ARMOR_RESPAWN) && s_items[k].objtype == OBJTYPE_SHIELD);
}

/* One of the level's own items, found earlier, is handed over when you enter:
 * keys, gadgets and objective items. Shields and ammo are used up. */
static s32 handedOver(s32 k)
{
	if (s_items[k].modelnum == MODEL_TARGETAMP) {
		return 0;   /* found, they're in your inventory as a gadget (itemGadget): the object would be a second entry */
	}
	return s_items[k].objtype == OBJTYPE_WEAPON || s_items[k].objtype == OBJTYPE_KEY
		|| s_items[k].objtype == OBJTYPE_BASIC;
}

static s16 *s_placeIdx;    /* per placement: its command index in this level's props, -1 if not here */

static s32 isNewSpot(u8 spottype)
{
	return spottype == SPOT_PAD || spottype == SPOT_INSIDE || spottype == SPOT_GUARD;
}

static u32 itemLen(const struct randoitem *it, u32 **orig, s32 norig, s32 stagenum)
{
	struct defaultobj tmp;

	if (it->homestage == stagenum && it->homeidx < norig) {
		return setupGetCmdLength(orig[it->homeidx]);
	}

	memset(&tmp, 0, sizeof(tmp));
	tmp.type = it->objtype;
	return setupGetCmdLength((u32 *)&tmp);
}

/* Write item `it` at `dst`, sitting where `spot` (the spot's original object) sat. */
static u32 makeItem(u32 *dst, const struct randoitem *it, const struct defaultobj *spot, s32 spotidx,
		u32 **orig, s32 norig, s32 stagenum)
{
	struct defaultobj *obj = (struct defaultobj *)dst;
	u32 len = itemLen(it, orig, norig, stagenum);

	if (it->homestage == stagenum && it->homeidx < norig) {
		/* its own object from this level: every field exactly as the game has it */
		memcpy(dst, orig[it->homeidx], len * sizeof(u32));
		if (it->homeidx != spotidx) {
			/* a start item waits hidden until handed over: as a pickup it shows */
			obj->flags &= ~OBJFLAG_UNCOLLECTABLE;
			obj->flags2 &= ~OBJFLAG2_INVISIBLE;
		}
	} else {
		memset(dst, 0, len * sizeof(u32));
		obj->extrascale = it->extrascale;
		obj->type = it->objtype;
		obj->modelnum = it->modelnum;
		obj->flags = it->flags;
		obj->flags2 = it->flags2;
		obj->flags3 = it->flags3;
		obj->maxdamage = it->maxdamage;
		obj->floorcol = 0x0fff;

		switch (it->objtype) {
		case OBJTYPE_WEAPON: {
			struct weaponobj *w = (struct weaponobj *)obj;
			w->weaponnum = it->weaponnum;
			w->dualweaponnum = -1;
			w->timer240 = -1;
			break;
		}
		case OBJTYPE_KEY:
			/* another level's key opens nothing here: its lock bits mean other
			 * doors in this level (at home its own object, above, has them) */
			((struct keyobj *)obj)->keyflags = 0;
			break;
		case OBJTYPE_AMMOCRATE:
			((struct ammocrateobj *)obj)->ammotype = it->extra;
			break;
		case OBJTYPE_SHIELD:
			/* 16.16 fixed, converted by setupCreateProps */
			*(s32 *)&((struct shieldobj *)obj)->initialamount = 0x00010000;
			break;
		}
	}

	obj->pad = spot->pad;
	obj->flags = (obj->flags & ~POSFLAGS) | (spot->flags & POSFLAGS);
	if (!(spot->flags & POSFLAGS)) {
		/* like the original: a gun on a table or in a rack is held in place,
		 * what's put there instead would sink to the floor, inside the furniture */
		obj->flags = (obj->flags & ~LIEFLAGS) | (spot->flags & LIEFLAGS);
	}
	obj->flags2 = (obj->flags2 & ~EXCLFLAGS) | (spot->flags2 & EXCLFLAGS);
	if (spot->flags & POSFLAGS) {
		/* dropped by a guard or out of a crate: sometimes it comes to rest with
		 * its middle just inside the floor, and the game sees no line to it */
		obj->flags2 |= OBJFLAG2_PICKUPWITHOUTLOS;
		obj->flags &= ~OBJFLAG_AIUNDROPPABLE;   /* (two of Chicago's items: a guard would keep them) */
	}

	if (it->modelnum == MODEL_SKEDARBOMB) {
		obj->extrascale = 0x0018;   /* modelled as the real thing, 9 m tall: its middle would be out of reach */
	}

	if (obj->type == OBJTYPE_WEAPON && (obj->flags & OBJFLAG_ASSIGNEDTOCHR)) {
		obj->flags |= OBJFLAG_WEAPON_AICANNOTUSE;   /* carried, never fired */
	}

	return len;
}

/*
 * Rebuild this level's props list. Every command keeps its index (tags,
 * renames, links, safes and containers all point by relative index):
 *  - a spot's command becomes the item placed there, where the spot's object sat;
 *  - one of this level's own items whose own place isn't a spot here (a start
 *    item, a place on other difficulties) is excluded on every difficulty;
 *  - tags and renames follow their item: to where it now is in this level, or
 *    to a hidden copy appended at the end when it left, so whatever took its
 *    place doesn't count as it.
 */
/* ------------------------------------------------------------ script spots
 *
 * A level script hands some objects to a character by tag
 * (give_object_to_chr): the stewardess's uniform, Villa's last basement
 * guard's keycard, G5's cloaked guards, Mr Blonde's DY357, Elvis's Farsight...
 * Those places are shuffled like any other. When a
 * shuffled item took such a place it gets a fresh tag, and the script's
 * handover and visibility commands (give, set/unset object flags) move to it.
 * So do places a script opens up: what's in Air Base's safe and Investigation's
 * secret compartment can only be picked up once the script says so.
 * The original item keeps its tag wherever it went, so objectives that check
 * "has the player got it" still find it.
 */
#define AICMD_GIVEOBJTOCHR   0x006a
#define AICMD_IFOBJCOMPLETE  0x0073   /* if objective X is complete: 4 bytes */
#define AICMD_SETOBJFLAG     0x00aa
#define AICMD_UNSETOBJFLAG   0x00ab
#define AICMD_SETOBJFLAG2    0x00ad
#define AICMD_UNSETOBJFLAG2  0x00ae
#define AICMD_DISABLEOBJ     0x0117
#define AICMD_THROWNON       0x005f   /* if weapon X is on object Y: 5 bytes */
#define AICMD_HUDMSG         0x00cb   /* 5 bytes */
#define TEXT_RECEIVED_AR34   0x2615   /* L_LEE_021 */
#define CHRNUM_ELVIS 0x00   /* on Attack Ship, Crash Site and Deep Sea */
#define AILIST_CRASHSITE_ELVIS 0x0404   /* func0404_elvis: hands over the proximity mines */
#define MAX_SCRIPT_SPOTS     16

struct scriptspot {
	s32 spot;     /* props index */
	s32 tmpl;     /* a tag command to copy */
	u8 oldtag, newtag;
	u8 carried;       /* the script hands it to a character */
	u8 hidden;        /* Villa: appears when the sniper is killed in time */
};

static s32 s_aiListId;   /* the AI list forEachAiCommand is in */

/* calls fn(cmd, type) for every command of every AI list of this stage */
static void forEachAiCommand(void (*fn)(u8 *cmd, s32 type, void *ctx), void *ctx)
{
	s32 i;

	if (!g_StageSetup.ailists) {
		return;
	}
	for (i = 0; g_StageSetup.ailists[i].list != NULL; i++) {
		u8 *cmd = g_StageSetup.ailists[i].list;
		s32 guard = 0;

		s_aiListId = g_StageSetup.ailists[i].id;

		while (guard++ < 100000) {
			s32 type = (cmd[0] << 8) | cmd[1];

			fn(cmd, type, ctx);
			if (type == AICMD_END) {
				break;
			}
			cmd += chraiGetCommandLength(cmd, 0);
		}
	}
}

#define VILLA_GUN1 0x8e   /* tag; 0x8f is the other hand's */

static u32 aiFlags(const u8 *cmd)   /* the flags of a set/unset object flag command */
{
	return ((u32)cmd[3] << 24) | (cmd[4] << 16) | (cmd[5] << 8) | cmd[6];
}

static void noteGives(u8 *cmd, s32 type, void *ctx)
{
	if (type == AICMD_GIVEOBJTOCHR || (type == AICMD_SETOBJFLAG2 && (aiFlags(cmd) & OBJFLAG2_PICKUPWITHOUTLOS))) {
		((u8 *)ctx)[cmd[2]] |= type == AICMD_GIVEOBJTOCHR ? 2 : 1;
	}
}

struct retagctx {
	struct scriptspot *s;
	s32 n;
	s32 stagenum;
	s32 rescue;       /* Rescue's lab coats: the random disables are switched off */
	u8 deadtag;
	const u8 *moved;  /* by tag: own items that lie somewhere else in this level */
	s32 shown;
	s32 patched;
};

/* Villa: kill the first sniper within 38 seconds and his two CMP150s appear. The
 * level has that pair twice with the same tags, so there are two places. The
 * script shows gun 1 twice and never gun 2: here it's one place after the other. */
static s32 villaReveal(struct retagctx *ctx, u8 *cmd, s32 type)
{
	s32 k, n = 0, want;

	if (type == AICMD_UNSETOBJFLAG && (aiFlags(cmd) & OBJFLAG_UNCOLLECTABLE) && (cmd[2] == VILLA_GUN1 || cmd[2] == VILLA_GUN1 + 1)) {
		want = cmd[2] - VILLA_GUN1;
	} else if (type == AICMD_UNSETOBJFLAG2 && (aiFlags(cmd) & OBJFLAG2_INVISIBLE) && cmd[2] == VILLA_GUN1) {
		want = ctx->shown++;
	} else {
		return 0;
	}
	for (k = 0; k < ctx->n; k++) {
		if (ctx->s[k].hidden && n++ == want) {
			cmd[2] = ctx->s[k].newtag;
			ctx->patched++;
			return 1;
		}
	}
	return 1;
}

static void retagCommand(u8 *cmd, s32 type, void *vctx)
{
	struct retagctx *ctx = vctx;
	s32 k;

	if (ctx->stagenum == STAGE_VILLA && villaReveal(ctx, cmd, type)) {
		return;
	}

	if (type == AICMD_GIVEOBJTOCHR || type == AICMD_SETOBJFLAG || type == AICMD_UNSETOBJFLAG
			|| type == AICMD_SETOBJFLAG2 || type == AICMD_UNSETOBJFLAG2) {
		for (k = 0; k < ctx->n; k++) {
			if (cmd[2] == ctx->s[k].oldtag) {
				cmd[2] = ctx->s[k].newtag;
				ctx->patched++;
				return;
			}
		}
	}
	/* a start item that the shuffle put somewhere else in its own level isn't given to you as well;
	 * Air Force One hides its mines until you have the equipment case: not where the shuffle put them */
	if (ctx->moved[cmd[2]] && (type == AICMD_GIVEOBJTOCHR || (type == AICMD_SETOBJFLAG && (aiFlags(cmd) & OBJFLAG_UNCOLLECTABLE))
			|| (type == AICMD_SETOBJFLAG2 && (aiFlags(cmd) & OBJFLAG2_INVISIBLE)))) {
		cmd[2] = ctx->deadtag;
		ctx->patched++;
	}
	/* Crash Site: Elvis only hands over his item before any objective is complete, and the first
	 * one (the medical scanner) is from the start once you found it elsewhere: not counted */
	if (ctx->stagenum == STAGE_CRASHSITE && type == AICMD_IFOBJCOMPLETE && cmd[2] == 0) {
		cmd[2] = 0xff;   /* no such objective: never true */
		ctx->patched++;
	}
	/* ...and in the randomizer what he has may be needed: he hands it over whatever you did first */
	if (ctx->stagenum == STAGE_CRASHSITE && type == AICMD_IFOBJCOMPLETE && s_aiListId == AILIST_CRASHSITE_ELVIS) {
		cmd[2] = 0xff;
		ctx->patched++;
	}
	/* Attack Ship: Elvis hands over what took the AR34's place, its own message is enough */
	if (ctx->stagenum == STAGE_ATTACKSHIP && type == AICMD_HUDMSG
			&& ((cmd[3] << 8) | cmd[4]) == TEXT_RECEIVED_AR34) {
		cmd[0] = AICMD_THROWNON >> 8;
		cmd[1] = AICMD_THROWNON & 0xff;
		cmd[2] = 0xff;
		cmd[3] = ctx->deadtag;   /* never true: on to the next command */
		ctx->patched++;
	}
	if (ctx->rescue && type == AICMD_DISABLEOBJ && (cmd[2] == 0x00 || (cmd[2] >= 0x3e && cmd[2] <= 0x41))) {
		cmd[2] = ctx->deadtag;   /* "keep 1 lab coat of 5 at random": off, the shuffle placed what's here */
		ctx->patched++;
	}
}

/* scratch memory while a level's list is rebuilt, zeroed. N64: from the level's
 * own pool, so it's only given back when the level ends (about 10 KB). */
static void *scratch(u32 bytes)
{
#ifndef PLATFORM_N64
	return calloc(1, bytes ? bytes : 1);
#else
	void *p = mempAlloc(ALIGN16(bytes + 1), MEMPOOL_STAGE);
	memset(p, 0, bytes);
	return p;
#endif
}

static void scratchFree(void *p)
{
#ifndef PLATFORM_N64
	free(p);
#endif
}

static void patchItems(s32 stagenum)
{
	u32 *p = g_StageSetup.props;
	u32 **orig, *buf, *dst;
	s32 n = 0, i, j, k, nappend = 0, nnew = 0, words = 0;
	s16 *placeOf, *homeAt, *homeNew, *appendedAt;
	u8 *killLink;
	s32 placed = 0, excluded = 0, retargeted = 0;
	s16 *tagOf = NULL, *tagCmd = NULL;
	struct scriptspot scr[MAX_SCRIPT_SPOTS];
	s32 nscript = 0, rescueCoats = 0, nmoved = 0, s;
	u8 movedTag[256];
	u8 deadTag = 0xff;

	if (!s_seedLoaded || !p) {
		return;
	}

	while (((struct defaultobj *)p)->type != OBJTYPE_END) {
		p += setupGetCmdLength(p);
		n++;
	}

	orig = scratch((n + 1) * sizeof(*orig));
	placeOf = scratch(n * sizeof(s16));
	homeAt = scratch(n * sizeof(s16));
	killLink = scratch(n);
	homeNew = scratch(s_numitems * sizeof(s16));
	appendedAt = scratch(s_numitems * sizeof(s16));

	p = g_StageSetup.props;
	for (i = 0; i <= n; i++) {
		orig[i] = p;
		if (i < n && (s_seedflags & SETTING_JP_ARMOR) && ((struct defaultobj *)p)->type == OBJTYPE_SHIELD) {
			((struct defaultobj *)p)->flags2 &= ~EXCLFLAGS;   /* the Japanese version has them on every difficulty */
		}
		if (i < n) {
			p += setupGetCmdLength(p);
			placeOf[i] = -1;
			homeAt[i] = -1;
		}
	}

	for (k = 0; k < s_numitems; k++) {
		homeNew[k] = -1;
		appendedAt[k] = -1;
		if (s_items[k].homestage == stagenum && s_items[k].homeidx < n) {
			homeAt[s_items[k].homeidx] = k;
		}
	}

#ifndef PLATFORM_N64
	if (!s_placeIdx) {
		s_placeIdx = malloc((s_numplaces + 1) * sizeof(s16));
	}
#else
	{
		static s16 placeidx[N64_MAX_PLACES];
		s_placeIdx = placeidx;
	}
#endif

	for (j = 0; j < s_numplaces; j++) {
		struct randoplace *pl = &s_places[j];
		s_placeIdx[j] = -1;
		if (pl->stage == stagenum && isNewSpot(pl->spottype) && pl->item < s_numitems) {
			continue;   /* appended below, once the hidden copies have their indices */
		}
		if (pl->stage == stagenum && pl->spot < n && pl->item < s_numitems) {
			if (((struct defaultobj *)orig[pl->spot])->type != pl->spottype) {
				RLOG("spot %d holds type %d, seed expects %d - skipped", pl->spot,
					((struct defaultobj *)orig[pl->spot])->type, pl->spottype);
				continue;
			}
			placeOf[pl->spot] = pl->item;
			s_placeIdx[j] = pl->spot;
			if (s_items[pl->item].homestage == stagenum) {
				homeNew[pl->item] = pl->spot;
			}
		}
	}

	/* Anywhere spots: checked here, appended after the hidden copies */
	for (j = 0; j < s_numplaces; j++) {
		struct randoplace *pl = &s_places[j];
		if (pl->stage != stagenum || !isNewSpot(pl->spottype) || pl->item >= s_numitems) {
			continue;
		}
		if ((pl->spottype == SPOT_INSIDE && (pl->spot >= n || ((struct defaultobj *)orig[pl->spot])->type != OBJTYPE_BASIC))
				|| (pl->spottype == SPOT_GUARD && (pl->spot >= n || ((struct defaultobj *)orig[pl->spot])->type != OBJTYPE_CHR))
				|| (pl->spottype == SPOT_PAD && pl->spot >= 0x1000)) {   /* (the pads load after this) */
			RLOG("new spot %d (kind %x) doesn't match this level - skipped", pl->spot, pl->spottype);
			continue;
		}
		s_placeIdx[j] = 0x7fff;   /* placed: index assigned below */
		if (s_items[pl->item].homestage == stagenum) {
			homeNew[pl->item] = 0x7fff;   /* stays in the level: no hidden copy */
		}
		nnew++;
	}

	/* hidden copies for own items whose place was taken and that left the level */
	for (i = 0; i < n; i++) {
		k = homeAt[i];
		if (k >= 0 && placeOf[i] >= 0 && placeOf[i] != k && homeNew[k] < 0) {
			appendedAt[k] = n + nappend++;
		}
	}

	/* the new spots' indices: after the hidden copies */
	for (j = 0, i = n + nappend; j < s_numplaces; j++) {
		if (s_placeIdx[j] == 0x7fff) {
			s_placeIdx[j] = i++;
			if (s_items[s_places[j].item].homestage == stagenum) {
				homeNew[s_places[j].item] = s_placeIdx[j];
			}
		}
	}

	/* script spots (see above): original tags, tags the scripts hand over */
	{
		u8 used[256], gives[256];
		s32 nt = 0xfe;

		tagOf = scratch(n * sizeof(s16));
		tagCmd = scratch(n * sizeof(s16));
		memset(used, 0, sizeof(used));
		memset(gives, 0, sizeof(gives));
		for (i = 0; i < n; i++) {
			tagOf[i] = -1;
			tagCmd[i] = -1;
		}
		for (i = 0; i < n; i++) {
			if (((struct defaultobj *)orig[i])->type == OBJTYPE_TAG) {
				struct tag *tg = (struct tag *)orig[i];
				s32 target = i + tg->cmdoffset;

				if (tg->tagnum < 256) {
					used[tg->tagnum] = 1;
				}
				if (target >= 0 && target < n) {
					tagOf[target] = tg->tagnum;
					tagCmd[target] = i;
				}
			}
		}
		forEachAiCommand(noteGives, gives);
		if (stageGetIndex(stagenum) == STAGEINDEX_VILLA) {
			gives[VILLA_GUN1] |= 4;
		}
		for (i = 0; i < n && nscript < MAX_SCRIPT_SPOTS; i++) {
			if (placeOf[i] >= 0 && placeOf[i] == homeAt[i] && tagOf[i] >= 0 && tagOf[i] <= 255 && (gives[tagOf[i]] & 2)
					&& s_numgivetag < MAX_GIVETAG) {   /* his own item, still in its place */
				s_giveTag[s_numgivetag] = tagOf[i];
				s_giveTagItem[s_numgivetag++] = placeOf[i];
			}
			if (placeOf[i] < 0 || tagOf[i] < 0 || tagOf[i] > 255 || !gives[tagOf[i]]
					|| (placeOf[i] == homeAt[i] && !(gives[tagOf[i]] & 4))) {
				continue;
			}
			while (nt > 0 && used[nt]) {
				nt--;
			}
			if (nt <= 0) {
				break;
			}
			used[nt] = 1;
			scr[nscript].spot = i;
			scr[nscript].tmpl = tagCmd[i];
			scr[nscript].oldtag = (u8)tagOf[i];
			scr[nscript].newtag = (u8)nt;
			scr[nscript].carried = (gives[tagOf[i]] & 2) != 0;
			scr[nscript].hidden = (gives[tagOf[i]] & 4) != 0;
			if (scr[nscript].carried && s_numgivetag < MAX_GIVETAG) {
				s_giveTag[s_numgivetag] = nt;
				s_giveTagItem[s_numgivetag++] = placeOf[i];
			}
			nscript++;
		}
		/* Rescue: lab coat 1's place shuffled -> the other four go, the random disables are off */
		if (stageGetIndex(stagenum) == STAGEINDEX_RESCUE) {
			for (i = 0; i < n; i++) {
				if (tagOf[i] == 0x00 && placeOf[i] >= 0 && placeOf[i] != homeAt[i]) {
					rescueCoats = 1;
				}
			}
		}
		/* own items that lie somewhere else in this level (their tags follow them) */
		memset(movedTag, 0, sizeof(movedTag));
		for (i = 0; i < n; i++) {
			k = homeAt[i];
			if (k >= 0 && homeNew[k] >= 0 && homeNew[k] != i && tagOf[i] >= 0 && tagOf[i] < 256) {
				movedTag[tagOf[i]] = 1;
				nmoved++;
			}
		}
		while (nt > 0 && used[nt]) {
			nt--;
		}
		deadTag = (u8)(nt > 0 ? nt : 0xff);
	}

	/* gun links whose guns changed: off */
	for (i = 0; i < n; i++) {
		if (((struct defaultobj *)orig[i])->type == OBJTYPE_LINKGUNS) {
			struct linkgunsobj *link = (struct linkgunsobj *)orig[i];
			s32 a = i + link->offset1, b = i + link->offset2;
			if ((a >= 0 && a < n && placeOf[a] >= 0) || (b >= 0 && b < n && placeOf[b] >= 0)) {
				killLink[i] = 1;
			}
		}
	}

	for (i = 0; i < n; i++) {
		words += placeOf[i] >= 0 ? itemLen(&s_items[placeOf[i]], orig, n, stagenum)
			: killLink[i] ? 1 : setupGetCmdLength(orig[i]);
	}
	for (k = 0; k < s_numitems; k++) {
		if (appendedAt[k] >= 0) {
			words += setupGetCmdLength(orig[s_items[k].homeidx]);
		}
	}
	for (j = 0; j < s_numplaces; j++) {
		if (s_placeIdx[j] >= n) {
			words += itemLen(&s_items[s_places[j].item], orig, n, stagenum);
		}
	}
	for (j = 0; j < s_numlocks; j++) {   /* keys to this level's extra locks, found elsewhere */
		if (s_locks[j].stage == stagenum && s_locks[j].item < s_numitems && found(s_locks[j].item)
				&& s_locks[j].door < n) {
			words += itemLen(&s_items[s_locks[j].item], orig, n, stagenum);
		}
	}
	for (s = 0; s < nscript; s++) {
		words += setupGetCmdLength(orig[scr[s].tmpl]);   /* the fresh tags */
	}
	words += setupGetCmdLength(orig[n]);

	buf = mempAlloc(ALIGN16(words * sizeof(u32)), MEMPOOL_STAGE);
	dst = buf;

	for (i = 0; i < n; i++) {
		if (placeOf[i] >= 0) {
			k = placeOf[i];
			makeItem(dst, &s_items[k], (struct defaultobj *)orig[i], i, orig, n, stagenum);
			for (s = 0; s < nscript; s++) {
				if (scr[s].spot == i && scr[s].carried) {
					((struct defaultobj *)dst)->flags2 |= OBJFLAG2_PICKUPWITHOUTLOS;   /* dropped later, as in makeItem */
					((struct defaultobj *)dst)->flags &= ~OBJFLAG_AIUNDROPPABLE;
					if (((struct defaultobj *)dst)->type == OBJTYPE_WEAPON) {
						/* kept out of the hand: Defense's hostage drops what she carries hidden
						 * (the Devastator's place), never what she holds */
						((struct defaultobj *)dst)->flags |= OBJFLAG_WEAPON_AICANNOTUSE;
					}
				}
				if (scr[s].spot == i && scr[s].hidden) {
					((struct defaultobj *)dst)->flags |= OBJFLAG_UNCOLLECTABLE;
					((struct defaultobj *)dst)->flags2 |= OBJFLAG2_INVISIBLE;
				}
			}
			if (gone(k)) {
				if (s_items[k].homestage == stagenum && handedOver(k) && s_numgive < MAX_GIVE) {
					s_giveIdx[s_numgive++] = i;   /* own item found elsewhere: handed over */
				} else {
					((struct defaultobj *)dst)->flags2 |= EXCLFLAGS;   /* already yours */
				}
			}
			dst += itemLen(&s_items[k], orig, n, stagenum);
			placed++;
		} else if (killLink[i]) {
			*dst++ = OBJTYPE_22;
		} else {
			u32 len = setupGetCmdLength(orig[i]);
			memcpy(dst, orig[i], len * sizeof(u32));
			if (homeAt[i] >= 0) {
				k = homeAt[i];
				if (found(k) && homeNew[k] < 0 && handedOver(k) && s_numgive < MAX_GIVE) {
					s_giveIdx[s_numgive++] = i;
				} else {
					((struct defaultobj *)dst)->flags2 |= EXCLFLAGS;
				}
				excluded++;
			}
			dst += len;
		}
	}

	for (i = n; i < n + nappend; i++) {
		for (k = 0; k < s_numitems; k++) {
			if (appendedAt[k] == i) {
				u32 len = setupGetCmdLength(orig[s_items[k].homeidx]);
				memcpy(dst, orig[s_items[k].homeidx], len * sizeof(u32));
				if (found(k) && handedOver(k) && s_numgive < MAX_GIVE) {
					s_giveIdx[s_numgive++] = i;
				} else {
					((struct defaultobj *)dst)->flags2 |= EXCLFLAGS;
				}
				dst += len;
			}
		}
	}

	/* Anywhere spots: new objects, in placement order (their indices above) */
	for (j = 0; j < s_numplaces; j++) {
		struct defaultobj where;
		s32 at = s_placeIdx[j];

		if (at < n) {
			continue;
		}
		k = s_places[j].item;
		memset(&where, 0, sizeof(where));
		switch (s_places[j].spottype) {
		case SPOT_PAD:
			where.pad = s_places[j].spot;
			break;
		case SPOT_INSIDE:
			where.pad = s_places[j].spot - at;   /* relative: the container's command */
			where.flags = OBJFLAG_INSIDEANOTHEROBJ;
			break;
		case SPOT_GUARD:
			where.pad = ((struct packedchr *)orig[s_places[j].spot])->chrnum;
			where.flags = OBJFLAG_ASSIGNEDTOCHR;
			break;
		}
		makeItem(dst, &s_items[k], &where, -1, orig, n, stagenum);
		if (s_places[j].spottype == SPOT_PAD) {
			((struct defaultobj *)dst)->flags |= OBJFLAG_FALL;   /* settle on the floor */
		}
		if (gone(k)) {
			if (s_items[k].homestage == stagenum && handedOver(k) && s_numgive < MAX_GIVE) {
				s_giveIdx[s_numgive++] = at;
			} else {
				((struct defaultobj *)dst)->flags2 |= EXCLFLAGS;
			}
		}
		dst += itemLen(&s_items[k], orig, n, stagenum);
		placed++;
	}

	/* the keys to this level's extra locks you've found: real keys, handed over at the start */
	for (j = 0, i = n + nappend + nnew; j < s_numlocks; j++) {
		struct defaultobj where;
		if (s_locks[j].stage != stagenum || s_locks[j].item >= s_numitems || !found(s_locks[j].item)
				|| s_locks[j].door >= n) {
			continue;
		}
		memset(&where, 0, sizeof(where));
		where.pad = ((struct defaultobj *)orig[s_locks[j].door])->pad;
		makeItem(dst, &s_items[s_locks[j].item], &where, -1, orig, n, stagenum);
		if (((struct defaultobj *)dst)->type == OBJTYPE_KEY) {
			((struct keyobj *)dst)->keyflags = 1u << s_locks[j].bit;
		}
		if (s_numgive < MAX_GIVE) {
			s_giveIdx[s_numgive++] = i;
		}
		dst += itemLen(&s_items[s_locks[j].item], orig, n, stagenum);
		i++;
	}

	/* fresh tags for the items that took a script spot (i = the next index) */
	for (s = 0; s < nscript; s++) {
		u32 len = setupGetCmdLength(orig[scr[s].tmpl]);

		memcpy(dst, orig[scr[s].tmpl], len * sizeof(u32));
		((struct tag *)dst)->tagnum = scr[s].newtag;
		((struct tag *)dst)->cmdoffset = scr[s].spot - i;
		dst += len;
		i++;
	}

	memcpy(dst, orig[n], setupGetCmdLength(orig[n]) * sizeof(u32));

	/* tags and renames follow their item */
	dst = buf;
	for (i = 0; i < n; i++) {
		struct defaultobj *obj = (struct defaultobj *)dst;
		s32 target = -1;

		if (rescueCoats && tagOf[i] >= 0x3e && tagOf[i] <= 0x41 && placeOf[i] < 0) {
			obj->flags2 |= EXCLFLAGS;   /* lab coats 2-5: the shuffle decides where the lab coat is */
		}

		if (obj->type == OBJTYPE_TAG) {
			target = i + ((struct tag *)obj)->cmdoffset;
		} else if (obj->type == OBJTYPE_RENAMEOBJ) {
			target = i + ((struct textoverride *)obj)->objoffset;
		}

		/* (an own item moved to an Anywhere spot follows too, even when nothing took its place) */
		if (target >= 0 && target < n && homeAt[target] >= 0
				&& (homeNew[homeAt[target]] >= 0 ? homeNew[homeAt[target]] : appendedAt[homeAt[target]]) >= 0
				&& (homeNew[homeAt[target]] >= 0 ? homeNew[homeAt[target]] : appendedAt[homeAt[target]]) != target) {
			k = homeAt[target];
			s32 to = homeNew[k] >= 0 ? homeNew[k] : appendedAt[k];
			if (obj->type == OBJTYPE_TAG) {
				((struct tag *)obj)->cmdoffset = to - i;
			} else {
				((struct textoverride *)obj)->objoffset = to - i;
			}
			retargeted++;
		}

		dst += setupGetCmdLength(dst);
	}

	g_StageSetup.props = buf;
	s_numplaced = placed;
	RLOG("stage 0x%02x: %d items placed (%d in new spots), %d own items moved out, %d hidden copies, %d tags/renames followed",
		stagenum, placed, nnew, excluded, nappend, retargeted);

	if (nscript > 0 || rescueCoats || nmoved > 0 || stagenum == STAGE_CRASHSITE || stagenum == STAGE_ATTACKSHIP) {
		struct retagctx ctx;

		ctx.s = scr;
		ctx.n = nscript;
		ctx.stagenum = stagenum;
		ctx.rescue = rescueCoats;
		ctx.deadtag = deadTag;
		ctx.moved = movedTag;
		ctx.patched = 0;
		ctx.shown = 0;
		forEachAiCommand(retagCommand, &ctx);
		for (s = 0; s < nscript; s++) {
			RLOG("script spot %d: tag 0x%02x -> 0x%02x (a shuffled item is handed over)", scr[s].spot, scr[s].oldtag, scr[s].newtag);
		}
		RLOG("script commands retargeted: %d%s", ctx.patched, rescueCoats ? " (Rescue lab coats: 1 shuffled, 4 removed)" : "");
	}

	scratchFree(orig);
	scratchFree(placeOf);
	scratchFree(homeAt);
	scratchFree(killLink);
	scratchFree(homeNew);
	scratchFree(appendedAt);
	scratchFree(tagOf);
	scratchFree(tagCmd);
}

/* ------------------------------------------------------------ hooks */

#ifndef PLATFORM_N64
/* test: PD_RANDO_PROPDUMP=1 writes $S/propdump/props-<stage>.txt (index type model
 * pad flags flags2) as loaded from the ROM, then quits. */
static void propDump(s32 stagenum)
{
	char path[64];
	u32 *p = g_StageSetup.props;
	s32 i = 0;
	FILE *f;

	snprintf(path, sizeof(path), "$S/propdump/props-%02x.txt", stagenum);
	fsCreateDir("$S/propdump");
	f = fsFileOpenWrite(path);
	if (!f || !p) {
		exit(1);
	}
	while (((struct defaultobj *)p)->type != OBJTYPE_END) {
		struct defaultobj *o = (struct defaultobj *)p;
		fprintf(f, "%d %d %d %d %08x %08x\n", i, o->type, o->modelnum, o->pad, o->flags, o->flags2);
		p += setupGetCmdLength(p);
		i++;
	}
	fclose(f);
	exit(0);
}

/* test/data: PD_RANDO_SPOTDUMP=1, 2 or 3 (Agent, Special Agent, Perfect Agent)
 * writes $S/propdump/spots-<stage>-<0|1|2>.txt once the level's scripts have
 * locked their doors, then quits. Raw material for Anywhere-mode hiding
 * spots (randomizer/survey/spots.py):
 *   S x y z room                      where the player starts
 *   P pad x y z room lift flags       every pad
 *   N pad nx ny nz ux uy uz y1 y2 z1 z2   its normal (which side of a door is its front), up and size
 *   W wp pad n1 n2 ...                guard route network (neighbour = waypoint index | flag bits)
 *   D idx pad keyflags flags flags2 doorflags doortype r1 r2 ...   doors (rooms they touch)
 *   O idx type model pad flags flags2 flags3 maxdamage live r1 ... every other object
 *   C idx chrnum pad body head spawnflags flags flags2 team live armed r1 ...  characters */
/* from how many places next to it can it be picked up? */
static struct coord s_standPos;   /* one of them */
static RoomNum s_standRooms[8];

static void standCheck(struct prop *prop, f32 eye, s32 *stand, s32 *los, s32 *losbg)
{
	static const f32 radii[] = { 30, 55, 80, 97 };
	s32 a;

	for (a = 0; a < 32 * 7 * ARRAYCOUNT(radii); a++) {
		struct coord pos;
		RoomNum in[21], above[21], best;
		f32 ang = (a % 32) * 2 * 3.14159265f / 32, ground;

		pos.x = prop->pos.x + sinf(ang) * radii[a / 32 % ARRAYCOUNT(radii)];
		pos.y = prop->pos.y + 150 - 45 * (a / (32 * ARRAYCOUNT(radii)));   /* a shelf's floor is below it */
		pos.z = prop->pos.z + cosf(ang) * radii[a / 32 % ARRAYCOUNT(radii)];
		bgFindRoomsByPos(&pos, in, above, 20, &best);
		if (in[0] == -1) {
			continue;
		}
		ground = cdFindGroundInfoAtCyl(&pos, 30, in, NULL, NULL, NULL, NULL, NULL, NULL);
		if (ground < -30000 || ground + eye - prop->pos.y > 200 || ground + eye - prop->pos.y < -200) {
			continue;
		}
		pos.y = ground + eye;
		bgFindRoomsByPos(&pos, in, above, 20, &best);
		if (in[0] == -1 || cdTestVolume(&pos, 30, in, CDTYPE_BG, true, 0, -eye + 30) != CDRESULT_NOCOLLISION) {
			continue;
		}
		(*stand)++;
		s_standPos = pos;
		memcpy(s_standRooms, in, sizeof(s_standRooms));
		s_standRooms[7] = -1;
		*los += cdTestLos05(&pos, in, &prop->pos, prop->rooms, CDTYPE_DOORS | CDTYPE_BG,
				GEOFLAG_WALL | GEOFLAG_BLOCK_SIGHT | GEOFLAG_BLOCK_SHOOT) != 0;
		*losbg += cdTestLos05(&pos, in, &prop->pos, prop->rooms, CDTYPE_BG,
				GEOFLAG_WALL | GEOFLAG_BLOCK_SIGHT | GEOFLAG_BLOCK_SHOOT) != 0;
	}
}

/* test: PD_RANDO_PADCHECK=pad,pad...: can something lying at these pads be picked up? */
static void padCheck(const char *opt)
{
	while (opt && *opt) {
		s32 padnum = atoi(opt), stand = 0, los = 0, losbg = 0;
		struct pad pad;
		struct prop fake;
		f32 ground;

		memset(&fake, 0, sizeof(fake));
		padUnpack(padnum, PADFIELD_POS | PADFIELD_ROOM, &pad);
		fake.pos = pad.pos;
		fake.rooms[0] = pad.room;
		fake.rooms[1] = -1;
		ground = cdFindGroundInfoAtCyl(&fake.pos, 5, fake.rooms, NULL, NULL, NULL, NULL, NULL, NULL);
		if (ground > -30000) {
			fake.pos.y = ground + 5;
		}
		standCheck(&fake, g_Vars.currentplayer->vv_eyeheight, &stand, &los, &losbg);
		RLOG("PAD %02x %d | stand %d los %d | y %.0f ground %.0f room %d", g_Vars.stagenum, padnum, stand, los, pad.pos.y, ground, pad.room);
		opt = strchr(opt, ',');
		opt = opt ? opt + 1 : NULL;
	}
	RLOG("PAD done");
	exit(0);
}

static void pickCheck(const char *opt)
{
	/* test: PD_RANDO_PICKCHECK=frames[,tag...]: uses the tagged objects (a switch,
	 * a terminal; a second apart), waits, then logs for every placed item whether
	 * it can be picked up from somewhere you can stand next to it */
	static s32 frames;
	struct player *pl = g_Vars.currentplayer;
	const char *c = strchr(opt, ',');
	s32 i, j, n = 0;

	frames++;
	for (; c; c = strchr(c + 1, ',')) {
		n++;
		if (frames == 60 + n * 90) {
			struct defaultobj *o = objFindByTagId(strtol(c + 1, NULL, 16));
			if (o) {
				o->hidden |= OBJHFLAG_ACTIVATED_BY_BOND;
			}
			RLOG("PICK use tag %s: %s", c + 1, o ? "ok" : "no such object");
		}
	}
	if (getenv("PD_RANDO_KILL") && g_InCutscene) {
		g_CutsceneSkipRequested = true;
	}
	if (getenv("PD_RANDO_KILL") && frames % 300 == 0) {
		struct chrdata *c = chrFindByLiteralId(strtol(getenv("PD_RANDO_KILL"), NULL, 16));
		RLOG("PICK f%d t%d cutscene %d chr %d action %d enabled %d", frames, g_Vars.lvframe60, g_InCutscene, c != NULL, c ? c->actiontype : -1, c && c->prop ? (c->prop->flags & PROPFLAG_ENABLED) != 0 : -1);
	}
	if (frames == 600 && getenv("PD_RANDO_KILL")) {   /* this character (hex) dies first */
		struct chrdata *chr = chrFindByLiteralId(strtol(getenv("PD_RANDO_KILL"), NULL, 16));
		struct coord dir = { 0, 0, 1 };
		if (chr && chr->prop) {
			chr->chrflags &= ~(CHRCFLAG_INVINCIBLE | CHRCFLAG_HIDDEN);
			propActivate(chr->prop);
			propEnable(chr->prop);
			chr->chrflags |= CHRCFLAG_NEVERSLEEP;
			chrDamageByMisc(chr, 10000, &dir, NULL, NULL);
		}
	}
	if (frames < atoi(opt)) {
		return;
	}
	for (i = 0; i < s_numtrack; i++) {
		struct defaultobj *obj = s_trackObj[i];
		struct prop *prop = obj ? obj->prop : NULL;
		s32 stand = 0, los = 0, losbg = 0, at = -1;
		f32 eye = pl->vv_eyeheight;   /* (the intro has you elsewhere) */

		for (j = 0; j < s_numplaces; j++) {
			if (s_places[j].stage == g_Vars.stagenum && s_places[j].item == s_trackItem[i]) {
				at = j;
			}
		}
		if (prop && !prop->parent) {
			standCheck(prop, eye, &stand, &los, &losbg);
		}
		if (prop) {
			struct modelrodata_bbox *bb = objFindBboxRodata(obj);
			f32 sc = obj->model ? obj->model->scale : 0;
			RLOG("PICKPOS %d: %.0f %.0f %.0f flags %x room %d size %.0f %.0f %.0f", at >= 0 ? s_places[at].spot : -1, prop->pos.x, prop->pos.y,
					prop->pos.z, obj->flags, prop->rooms[0], bb ? (bb->xmax - bb->xmin) * sc : 0, bb ? (bb->ymax - bb->ymin) * sc : 0,
					bb ? (bb->zmax - bb->zmin) * sc : 0);
		}
		RLOG("PICK %02x %x %d | stand %d los %d losbg %d | %s%s%s%s| %s", g_Vars.stagenum, at >= 0 ? s_places[at].spottype : 0,
				at >= 0 ? s_places[at].spot : -1, stand, los, losbg, prop ? "" : "GONE ",
				prop && prop->parent ? "CARRIED " : "",
				prop && (obj->flags & OBJFLAG_UNCOLLECTABLE) ? "LOCKED " : prop && (obj->flags2 & OBJFLAG2_INVISIBLE) ? "INVISIBLE " : "",
				prop && (obj->flags2 & OBJFLAG2_PICKUPWITHOUTLOS) ? "NOLOS " : "", s_items[s_trackItem[i]].name);
	}
	RLOG("PICK done");
	exit(0);
}

/* test: PD_RANDO_DROPCHECK=1 kills everyone who carries a placed item 2 s into
 * play and logs 6 s later what became of the item */
static s32 ammoTypeOf(s32 weaponnum, s32 func);

static void dropCheck(void)
{
	static s32 frames;
	static struct chrdata *carrier[MAX_TRACK];
	s32 i;

	frames++;
	for (i = 0; i < s_numtrack; i++) {
		struct defaultobj *obj = s_trackObj[i];
		struct prop *prop = obj ? obj->prop : NULL;

		if ((frames == 120 || frames == 400 || frames == 700) && prop && prop->parent && prop->parent->type == PROPTYPE_CHR && prop->parent->chr) {
			struct coord dir = { 0, 0, 1 };
			struct chrdata *chr = prop->parent->chr;

			carrier[i] = chr;
			if (chr->actiontype == ACT_DIE || chr->actiontype == ACT_DEAD) {
				continue;
			}
			chr->chrflags &= ~(CHRCFLAG_INVINCIBLE | CHRCFLAG_HIDDEN);
			chr->chrflags |= CHRCFLAG_NEVERSLEEP;   /* as if you stood near it */
			propActivate(chr->prop);
			propEnable(chr->prop);
			chrSetShield(chr, 0);
			chrDamageByMisc(chr, 10000, &dir, NULL, NULL);
		}
		if (frames == 1500 && carrier[i]) {
			struct chrdata *chr = carrier[i];

			RLOG("DROP %02x chr %02x action %d hidden %x | %s | flags %x hidden %x | %s", g_Vars.stagenum, chr->chrnum, chr->actiontype,
					chr->chrflags, !prop ? "GONE" : prop->parent ? "STILL CARRIED" : "dropped", obj ? obj->flags : 0,
					obj ? obj->hidden : 0, s_items[s_trackItem[i]].name);
			if (prop && !prop->parent) {
				s32 stand = 0, los = 0, losbg = 0;
				standCheck(prop, g_Vars.currentplayer->vv_eyeheight, &stand, &los, &losbg);
				RLOG("DROP   stand %d los %d losbg %d%s", stand, los, losbg, los ? "" : "  <-- OUT OF REACH");
				{
					/* the game's own pickup test, standing there, with another of the same already in the inventory */
					struct player *pl = g_Vars.currentplayer;
					struct coord was = pl->prop->pos;
					RoomNum rooms[8];
					f32 verta = pl->vv_verta;
					s32 op, wpn = obj->type == OBJTYPE_WEAPON ? ((struct weaponobj *)obj)->weaponnum : -1;

					if (wpn >= 0 && getenv("PD_RANDO_DROPCHECK")[0] == '2') {
						invGiveSingleWeapon(wpn);
						if (ammoTypeOf(wpn, 0)) {
							bgunSetAmmoQuantity(ammoTypeOf(wpn, 0), 900);
						}
					}
					pl->prop->pos = s_standPos;
					memcpy(rooms, pl->prop->rooms, sizeof(rooms));
					memcpy(pl->prop->rooms, s_standRooms, sizeof(rooms));
					pl->vv_verta = 0;
					op = objTestForPickup(prop);
					propExecuteTickOperation(prop, op);
					pl->prop->pos = was;
					memcpy(pl->prop->rooms, rooms, sizeof(rooms));
					pl->vv_verta = verta;
					RLOG("DROP   the game's own pickup: op %d, %s%s", op, found(s_trackItem[i]) ? "found" : "NOT FOUND",
							wpn >= 0 ? "" : " (not a weapon)");
				}
				if (prop) RLOG("DROPPOS %.0f %.0f %.0f enabled %d", prop->pos.x, prop->pos.y, prop->pos.z, (prop->flags & PROPFLAG_ENABLED) != 0);
			}
		}
	}
	if (frames >= 1500) {
		RLOG("DROP done");
		exit(0);
	}
}

/* test: PD_RANDO_FACECHECK=chr,angle (hex, degrees): stand 2 m in front of the
 * character, look at them, kill them and follow what they drop */
extern bool g_CutsceneSkipRequested;

static void faceCheck(const char *opt)
{
	static s32 frames;
	s32 chrnum = 0, deg = 0, i;
	struct chrdata *chr;
	struct player *pl = g_Vars.currentplayer;

	sscanf(opt, "%x,%d", &chrnum, &deg);
	chr = chrFindByLiteralId(chrnum);
	if (g_Vars.tickmode != TICKMODE_NORMAL || g_InCutscene) {
		g_CutsceneSkipRequested = true;
		return;   /* the intro */
	}
	frames++;
	if (!chr || !chr->prop) {
		RLOG("FACE no such character at frame %d", frames);
		exit(0);
	}
	for (i = 0; i < s_numtrack; i++) {   /* who has it: every change */
		static struct prop *was[MAX_TRACK];
		static s32 seen[MAX_TRACK];
		struct prop *now = s_trackObj[i] ? s_trackObj[i]->prop : NULL;
		struct prop *par = now ? now->parent : NULL;

		if (s_items[s_trackItem[i]].kind == RKIND_CLEARANCE && (!seen[i] || par != was[i])) {
			seen[i] = 1;
			was[i] = par;
			RLOG("FACE f%d %s: prop %d, held by %x (type %d), chr %x action %d", frames, s_items[s_trackItem[i]].name, now != NULL,
					par && par->type == PROPTYPE_CHR ? par->chr->chrnum : -1, par ? par->type : -1, chrnum, chr->actiontype);
		}
	}
	if (frames == 120) {
		f32 ang = deg * 3.14159265f / 180.0f;
		struct coord pos = chr->prop->pos;
		RoomNum in[21], above[21], best;
		pos.x += sinf(ang) * 150;
		pos.z += cosf(ang) * 150;
		bgFindRoomsByPos(&pos, in, above, 20, &best);
		in[7] = -1;
		chr->chrflags |= CHRCFLAG_NEVERSLEEP;
		{
			f32 ground = cdFindGroundInfoAtCyl(&pos, 30, in, NULL, NULL, NULL, NULL, NULL, NULL);
			propDeregisterRooms(pl->prop);
			pl->prop->pos = pos;
			roomsCopy(in, pl->prop->rooms);
			propRegisterRooms(pl->prop);
			pl->vv_manground = pl->vv_ground = ground;
			pl->vv_theta = 360.0f - (deg + 180) % 360;
			pl->vv_verta = -20;
			pl->unk1c64 = 1;
			RLOG("FACE moved to %.0f %.0f %.0f (ground %.0f), chr at %.0f %.0f %.0f", pos.x, pos.y, pos.z, ground, chr->prop->pos.x, chr->prop->pos.y, chr->prop->pos.z);
		}
	}
	if (frames == 240) {
		struct coord dir = { 0, 0, 1 };
		RLOG("FACE you at %.0f %.0f %.0f, chr on screen %d", pl->prop->pos.x, pl->prop->pos.y, pl->prop->pos.z,
				(chr->prop->flags & PROPFLAG_ONTHISSCREENTHISTICK) != 0);
		chrDamageByMisc(chr, 10000, &dir, NULL, NULL);
	}
	for (i = 0; i < s_numtrack && (frames == 239 || frames >= 240); i++) {
		struct defaultobj *obj = s_trackObj[i];
		struct prop *prop = obj ? obj->prop : NULL;
		static struct prop *it;

		if (frames == 239 && prop && prop->parent == chr->prop) {
			it = prop;
			RLOG("FACE carries %s", s_items[s_trackItem[i]].name);
		}
		if (prop && prop == it && (frames % 240 == 0 || frames == 1500)) {
			s32 stand = 0, los = 0, losbg = 0;
			f32 ground = cdFindGroundInfoAtCyl(&prop->pos, 5, prop->rooms, NULL, NULL, NULL, NULL, NULL, NULL);
			if (!prop->parent) {
				standCheck(prop, pl->vv_eyeheight, &stand, &los, &losbg);
			}
			RLOG("FACE f%d %s pos %.0f %.0f %.0f ground %.1f (item %.1f above) room %d | stand %d los %d | from the body %.0f", frames, prop->parent ? "carried" : "dropped",
					prop->pos.x, prop->pos.y, prop->pos.z, ground, prop->pos.y - ground, prop->rooms[0], stand, los,
					sqrtf((prop->pos.x - chr->prop->pos.x) * (prop->pos.x - chr->prop->pos.x) + (prop->pos.z - chr->prop->pos.z) * (prop->pos.z - chr->prop->pos.z)));
		}
	}
	if (frames >= 1500) {
		RLOG("FACE done");
		exit(0);
	}
}

/* test: PD_RANDO_GIVECHECK=chr,ailist (hex): puts the character next to you and
 * starts the script in which they hand something over; logs what you then have */
static void giveCheck(const char *opt)
{
	static s32 frames;
	s32 chrnum = 0, list = 0, i, n = 0;
	struct chrdata *chr;

	if (g_Vars.tickmode == TICKMODE_CUTSCENE && (!getenv("PD_RANDO_GIVECUT") || s_numsay > 0)) {   /* messages are off in the intro: skip it */
		g_CutsceneSkipRequested = true;
		return;
	}
	sscanf(opt, "%x,%x", &chrnum, &list);
	chr = chrFindByLiteralId(chrnum);
	frames++;
	if (frames == 200 && chr && chr->prop) {
		struct prop *pl = g_Vars.currentplayer->prop;

		chr->chrflags &= ~CHRCFLAG_HIDDEN;
		propActivate(chr->prop);
		propEnable(chr->prop);
		RLOG("GIVE chr moved next to you: %d", chrMoveToPos(chr, &pl->pos, pl->rooms, 0, true));
		RLOG("GIVE objective 1 complete: %d", objectiveCheck(0) == OBJECTIVE_COMPLETE);
		if (g_Vars.stagenum == STAGE_CRASHSITE) {
			u8 *cmd = ailistFindById(AILIST_CRASHSITE_ELVIS);
			s32 left = 0, guard = 0, type;

			while (cmd && guard++ < 10000 && (type = (cmd[0] << 8) | cmd[1]) != AICMD_END) {
				left += type == AICMD_IFOBJCOMPLETE && cmd[2] != 0xff;
				cmd += chraiGetCommandLength(cmd, 0);
			}
			RLOG("GIVE Elvis's objective checks left: %d", left);
		}
		chr->chrpreset1 = pl->chr->chrnum;
		chr->ailist = ailistFindById(list);
		chr->aioffset = 0;
	}
	if (getenv("PD_RANDO_GIVEBUSY") && frames >= 60 && frames < 700 && frames % 15 == 0) {   /* as after picking up a pile of guns */
		char busy[32];
		snprintf(busy, sizeof(busy), "Other message %d.\n", frames);
		hudmsgCreateWithFlags(busy, HUDMSGTYPE_DEFAULT, HUDMSGFLAG_ONLYIFALIVE | HUDMSGFLAG_ALLOWDUPES);
	}
	if (frames == 1200) {
		for (i = 0; i < s_numtrack; i++) {
			struct defaultobj *obj = s_trackObj[i];
			struct prop *prop = obj ? obj->prop : NULL;

			if (found(s_trackItem[i])) {
				RLOG("GIVE found: %s", s_items[s_trackItem[i]].name);
				n++;
			} else if (prop && prop->parent && prop->parent->type == PROPTYPE_CHR && prop->parent->chr) {
				struct chrdata *c = prop->parent->chr;
				RLOG("GIVE %s: %s chr %02x", s_items[s_trackItem[i]].name,
						prop == c->weapons_held[0] || prop == c->weapons_held[1] ? "IN THE HAND of" : "hidden on", c->chrnum);
			} else if (prop) {
				struct coord d;
				RLOG("GIVE %s: on the floor at %.0f %.0f %.0f", s_items[s_trackItem[i]].name, prop->pos.x, prop->pos.y, prop->pos.z);
				d.x = prop->pos.x - g_Vars.currentplayer->prop->pos.x;
				d.z = prop->pos.z - g_Vars.currentplayer->prop->pos.z;
				if (d.x * d.x + d.z * d.z < 1000.0f * 1000.0f) {   /* dropped near you: walk up to it, the game's own pickup */
					struct player *pl = g_Vars.currentplayer;
					s32 stand = 0, los = 0, losbg = 0, op;

					standCheck(prop, pl->vv_eyeheight, &stand, &los, &losbg);
					pl->prop->pos = s_standPos;
					memcpy(pl->prop->rooms, s_standRooms, sizeof(s_standRooms));
					pl->vv_verta = 0;
					op = objTestForPickup(prop);
					propExecuteTickOperation(prop, op);
					RLOG("GIVE   from %d cm, line of sight %d: op %d, %s", stand, los, op, found(s_trackItem[i]) ? "found" : "NOT FOUND");
				}
			}
		}
		RLOG("GIVE done: %d", n);
		exit(0);
	}
}

/* test: PD_RANDO_MINECHECK=1: holding 5 of them, put a mine or bug where the
 * level wants it and log the level's script flags (=0: with the original count) */
static s32 thrownOn(s32 weaponnum, s32 tagnum);

static void mineCheck(void)
{
	static const struct { s32 stage, weapon, ammo, tags[3]; } want[] = {
		{ STAGE_AIRFORCEONE, WEAPON_TIMEDMINE, AMMOTYPE_TIMED_MINE, { 0x02, -1, -1 } },
		{ STAGE_CHICAGO, WEAPON_REMOTEMINE, AMMOTYPE_REMOTE_MINE, { 0x08, -1, -1 } },
		{ STAGE_CHICAGO, WEAPON_TRACERBUG, AMMOTYPE_BUG, { 0x0c, -1, -1 } },
		{ STAGE_INFILTRATION, WEAPON_COMMSRIDER, AMMOTYPE_BUG, { 0x07, -1, -1 } },
		{ STAGE_SKEDARRUINS, WEAPON_TARGETAMPLIFIER, AMMOTYPE_BUG, { 0x01, 0x02, 0x03 } },
	};
	static s32 frames;
	s32 i, k;

	frames++;
	for (i = 0; i < ARRAYCOUNT(want); i++) {
		if (want[i].stage != g_Vars.stagenum) {
			continue;
		}
		if (frames == 200) {
			bgunSetAmmoQuantity(want[i].ammo, 5);
			if (g_Vars.stagenum == STAGE_CHICAGO && i == 1) {
				struct defaultobj *o = objFindByTagId(0x06);
				if (o && o->prop) {
					struct prop *prop = o->prop;
					propExecuteTickOperation(prop, propPickupByPlayer(prop, false));
				}
			}
		}
		for (k = 0; k < 3; k++) {
			struct defaultobj *o = want[i].tags[k] >= 0 ? objFindByTagId(want[i].tags[k]) : NULL;
			if (frames == 400 + k * 240 && o && o->prop) {
				struct gset gset = { 0 };
				struct weaponobj *w;

				gset.weaponnum = want[i].weapon;
				if (g_Vars.stagenum == STAGE_AIRFORCEONE) {
					g_StageFlags |= 0x00800000;
				}
				w = weaponCreateProjectileFromGset(playermgrGetModelOfWeapon(want[i].weapon), &gset, NULL);
				if (w && w->base.prop) {
					if (g_Vars.stagenum == STAGE_AIRFORCEONE) {
						Mtxf mtx;
						struct coord pos = o->prop->pos;
						RoomNum rooms[2] = { o->prop->rooms[0], -1 };

						mtx4LoadIdentity(&mtx);
						pos.y += 40;
						pos.x += 60;
						w->base.flags &= ~OBJFLAG_FALL;
						func0f06a730(&w->base, &pos, &mtx, rooms, &pos);
						w->timer240 = 600;
						propActivate(w->base.prop);
						propEnable(w->base.prop);
					} else {
						propReparent(w->base.prop, o->prop);
					}
					bgunSetAmmoQuantity(want[i].ammo, bgunGetAmmoCount(want[i].ammo) - 1);
					RLOG("MINE weapon %d put on tag %02x, %d left", want[i].weapon, want[i].tags[k], bgunGetAmmoCount(want[i].ammo));
				}
			}
		}
	}
	if (frames % 120 == 0) {
		RLOG("MINE %d: stage flags %08x difficulty %d tracer on limo %d landed %d script count %d", frames, g_StageFlags, lvGetDifficulty(), thrownOn(WEAPON_TRACERBUG, 0x0c), weaponFindLanded(WEAPON_TRACERBUG) != NULL, randoScriptAmmo(AMMOTYPE_BUG, bgunGetAmmoCount(AMMOTYPE_BUG)));
	}
	if (frames >= 1500) {
		RLOG("MINE done");
		exit(0);
	}
}

static void spotDump(s32 stagenum)
{
	char path[64];
	u32 *p = g_StageSetup.props;
	s32 i, j;
	FILE *f;
	struct pad pad;

	snprintf(path, sizeof(path), "$S/propdump/spots-%02x-%d.txt", stagenum, lvGetDifficulty());
	fsCreateDir("$S/propdump");
	f = fsFileOpenWrite(path);
	if (!f || !p || !g_PadsFile) {
		exit(1);
	}

	if (g_Vars.currentplayer && g_Vars.currentplayer->prop) {
		struct prop *pp = g_Vars.currentplayer->prop;
		fprintf(f, "S %d %d %d %d\n", (s32)pp->pos.x, (s32)pp->pos.y, (s32)pp->pos.z, pp->rooms[0]);
	}

	for (i = 0; i < g_PadsFile->numpads; i++) {
		padUnpack(i, PADFIELD_POS | PADFIELD_ROOM | PADFIELD_LIFT | PADFIELD_FLAGS | PADFIELD_NORMAL | PADFIELD_UP | PADFIELD_BBOX, &pad);
		fprintf(f, "N %d %f %f %f %f %f %f %d %d %d %d\n", i, pad.normal.f[0], pad.normal.f[1], pad.normal.f[2],
				pad.up.f[0], pad.up.f[1], pad.up.f[2], (s32)pad.bbox.ymin, (s32)pad.bbox.ymax, (s32)pad.bbox.zmin,
				(s32)pad.bbox.zmax);
		fprintf(f, "P %d %d %d %d %d %d %x\n", i, (s32)pad.pos.x, (s32)pad.pos.y, (s32)pad.pos.z, pad.room,
				pad.liftnum, pad.flags);
	}

	if (g_StageSetup.waypoints) {
		for (i = 0; g_StageSetup.waypoints[i].padnum >= 0; i++) {
			s32 *n = g_StageSetup.waypoints[i].neighbours;
			fprintf(f, "W %d %d", i, g_StageSetup.waypoints[i].padnum);
			for (j = 0; n && n[j] >= 0; j++) {
				fprintf(f, " %d", n[j]);
			}
			fprintf(f, "\n");
		}
	}

	for (i = 0; ((struct defaultobj *)p)->type != OBJTYPE_END; i++, p += setupGetCmdLength(p)) {
		struct defaultobj *o = (struct defaultobj *)p;
		struct prop *prop = NULL;
		s16 *rooms = NULL;

		if (o->type == OBJTYPE_CHR) {
			struct packedchr *pc = (struct packedchr *)p;
			struct chrdata *chr = chrFindByLiteralId(pc->chrnum);
			prop = chr ? chr->prop : NULL;
			fprintf(f, "C %d %d %d %d %d %x %x %x %d %d %d", i, pc->chrnum, pc->padnum, pc->bodynum, pc->headnum,
					pc->spawnflags, pc->flags, pc->flags2, pc->team, prop != NULL,
					chr && (chr->weapons_held[0] || chr->weapons_held[1]));
		} else if (o->type == OBJTYPE_DOOR) {
			struct doorobj *d = (struct doorobj *)p;
			prop = o->prop;
			fprintf(f, "D %d %d %x %x %x %x %d", i, o->pad, d->keyflags, o->flags, o->flags2, d->doorflags, d->doortype);
		} else if (o->type <= OBJTYPE_SHIELD ? o->type != OBJTYPE_LINKGUNS && o->type != OBJTYPE_GRENADEPROB
					&& o->type != OBJTYPE_LINKLIFTDOOR && o->type != OBJTYPE_DOORSCALE
				: (o->type >= OBJTYPE_GASBOTTLE && o->type != OBJTYPE_RENAMEOBJ && o->type != OBJTYPE_PADLOCKEDDOOR
					&& o->type != OBJTYPE_SAFEITEM && o->type != OBJTYPE_CAMERAPOS && o->type != OBJTYPE_END
					&& o->type != OBJTYPE_PADEFFECT && o->type != OBJTYPE_29)) {
			/* a real object (struct defaultobj); not a briefing, tag, link or objective command */
			prop = o->prop;
			fprintf(f, "O %d %d %d %d %x %x %x %d %d", i, o->type, o->modelnum, o->pad, o->flags, o->flags2,
					o->flags3, o->maxdamage, prop != NULL);
		} else {
			continue;
		}
		rooms = prop ? prop->rooms : NULL;
		for (j = 0; rooms && j < 8 && rooms[j] != -1; j++) {
			fprintf(f, " %d", rooms[j]);
		}
		fprintf(f, "\n");
	}
	fclose(f);
	exit(0);
}
#endif

void randoPatchSetup(s32 stagenum)
{
#ifndef PLATFORM_N64
	const char *dump = getenv("PD_RANDO_PROPDUMP");
	if (dump && dump[0] == '1' && !g_Vars.normmplayerisrunning) {
		propDump(stagenum);
	}
	dump = getenv("PD_RANDO_SPOTDUMP");
	if (dump && dump[0] >= '1' && dump[0] <= '3') {
		lvSetDifficulty(dump[0] - '1');
	}
	if (randoActive() && (getenv("PD_RANDO_PICKCHECK") || getenv("PD_RANDO_DROPCHECK") || getenv("PD_RANDO_MINECHECK")
			|| getenv("PD_RANDO_GIVECHECK") || getenv("PD_RANDO_FACECHECK"))) {
		lvSetDifficulty(seedMenuDifficulty());   /* (--boot-stage starts on Agent) */
		if (getenv("PD_RANDO_MINECHECK") || getenv("PD_RANDO_OWN")) {   /* this level's own items are yours */
			s32 k;
			for (k = 0; k < s_numitems; k++) {
				if (s_items[k].homestage == stagenum && s_items[k].kind == RKIND_ITEM) {
					s_found[k >> 5] |= 1u << (k & 31);
				}
			}
		}
	}
	if (getenv("PD_RANDO_UNLOCKDUMP")) {
		unlockDump();
	}
#endif
	if (s_visit >= 0) {
		visitLeave();
	}
	s_numgive = 0;
	s_objchecks = 0;
	droppedReset();
	s_numtrack = 0;
	s_numsay = 0;
	s_sayId = -1;
	s_numannounce = s_nextannounce = 0;
	s_numgivetag = 0;
	s_kingLocked = 0;
	s_kingdoor[0] = s_kingdoor[1] = NULL;
	s_g5Backup = 0;

	if (!randoActive() || g_Vars.normmplayerisrunning) {
		return;
	}

	scriptFixes(stagenum);

	pdModeApply();
	mirrorStageStart(stagenum);

	patchItems(stagenum);

	if (randoCarries()) {
		s_visit = soloIndexOfStage(stagenum);
		s_died = s_completed = s_snapValid = s_playerReady = s_findPending = 0;
		s_visitsecs = 0;
		runLog("--> Enter %s (%d items placed here)", s_stagenames[s_visit], s_numplaced);
	}
}

/* Extra locks: lock this level's chosen doors (both halves of a double door). */
static void extraLocksApply(s32 stagenum)
{
	s32 j;

	for (j = 0; j < s_numlocks; j++) {
		struct defaultobj *obj;
		if (s_locks[j].stage != stagenum) {
			continue;
		}
		obj = setupGetObjByCmdIndex(s_locks[j].door);
		if (obj && obj->type == OBJTYPE_DOOR) {
			struct doorobj *door = (struct doorobj *)obj;
			u32 bit = 1u << s_locks[j].bit;
			door->keyflags |= bit;
			if (door->sibling) {
				door->sibling->keyflags |= bit;
			}
			RLOG("extra lock on door %d%s (key %s)", s_locks[j].door, door->sibling ? " and its other half" : "",
					found(s_locks[j].item) ? "handed over" : "not found yet");
		} else {
			RLOG("extra lock: command %d isn't a door here - skipped", s_locks[j].door);
		}
	}
}

void randoStageStarted(s32 stagenum)
{
	if (!randoActive() || g_Vars.normmplayerisrunning) {
		return;
	}


	if (stagenum == STAGE_SKEDARRUINS && !goalMet()) {
		kingDoorsLock();
	}

	extraLocksApply(stagenum);

	s_givePending = s_numgive > 0;
	s_scriptHad = 0;

	if (s_seedLoaded) {   /* always on */
		optionsSetShowMissionTime(4, true);   /* (player 1's) */
		optionsSetCutsceneSubtitles(true);
	}

	if (s_seedLoaded) {
		s32 j, live = 0, total = 0;
		for (j = 0; j < s_numplaces; j++) {
			if (s_places[j].stage == stagenum) {
				s32 at = s_placeIdx ? s_placeIdx[j] : -1;
				struct defaultobj *obj = at >= 0 ? setupGetObjByCmdIndex(at) : NULL;
				const struct randoitem *it = &s_items[s_places[j].item];
				total++;
				live += obj && obj->prop ? 1 : 0;
				if (obj && obj->prop && s_numtrack < MAX_TRACK) {
					s_trackObj[s_numtrack] = obj;
					s_trackItem[s_numtrack++] = s_places[j].item;
				}
				RLOG("  %s %d: %s (type %d model %d) %s", s_places[j].spottype == SPOT_PAD ? "pad"
						: s_places[j].spottype == SPOT_INSIDE ? "crate" : s_places[j].spottype == SPOT_GUARD ? "guard" : "spot",
					s_places[j].spot, it->name,
					obj ? obj->type : -1, obj ? obj->modelnum : -1, obj && obj->prop ? "spawned" : "NOT spawned");
			}
		}
		RLOG("stage 0x%02x: %d of %d placed items spawned", stagenum, live, total);
	}
}

static void announce(const char *text)
{
	s32 i, j;

	for (i = 0; i < s_numannounce; i++) {   /* two of the same gun: once */
		for (j = 0; j < (s32)sizeof(s_announce[0]) - 1 && text[j] && s_announce[i][j] == text[j]; j++);
		if (j == sizeof(s_announce[0]) - 1 || s_announce[i][j] == text[j]) {
			return;
		}
	}
	if (s_numannounce < MAX_ANNOUNCE) {
		for (j = 0; j < (s32)sizeof(s_announce[0]) - 1 && text[j]; j++) {
			s_announce[s_numannounce][j] = text[j];
		}
		s_announce[s_numannounce++][j] = '\0';
	}
}

static void announceTick(void)
{
	s32 i;

	for (i = 0; i < g_NumHudMessages; i++) {
		if (g_HudMessages[i].state != HUDMSGSTATE_FREE && g_HudMessages[i].type == HUDMSGTYPE_DEFAULT) {
			return;   /* the one before */
		}
	}
	hudmsgCreateWithFlags(s_announce[s_nextannounce], HUDMSGTYPE_DEFAULT, HUDMSGFLAG_ONLYIFALIVE | HUDMSGFLAG_ALLOWDUPES);
	for (i = 0; i < g_NumHudMessages; i++) {
		if (g_HudMessages[i].state != HUDMSGSTATE_FREE && g_HudMessages[i].type == HUDMSGTYPE_DEFAULT) {
			s_nextannounce++;   /* (else the list is full: again next time) */
			return;
		}
	}
}

/* Your own level's items you found elsewhere: their real objects (tags and
 * all, so objectives count them) are handed over once play runs. */
static void giveOwnItems(void)
{
	s32 i;
	s32 ammo[ARRAYCOUNT(g_Vars.currentplayer->ammoheldarr)];

	/* a gun handed over again brings no ammo: you carry your own */
	for (i = 0; i < ARRAYCOUNT(ammo); i++) {
		ammo[i] = g_Vars.currentplayer->ammoheldarr[i];
	}

	for (i = 0; i < s_numgive; i++) {
		struct defaultobj *obj = setupGetObjByCmdIndex(s_giveIdx[i]);
		if (obj && obj->prop) {
			struct prop *prop = obj->prop;   /* the pickup of a used-up object clears obj->prop */
			s32 cutscene = g_Vars.in_cutscene, op;

			if (s_seedflags & SETTING_SHOW_HANDOVER) {   /* "Announce carried items when a level starts" */
				char *text = invGetPickupTextByObj(obj), buffer[100] = "";
				if (!text && obj->type == OBJTYPE_WEAPON) {
					weaponGetPickupText(buffer, ((struct weaponobj *)obj)->weaponnum, false);
					text = buffer;
				}
				if (text) {
					announce(text);
				}
			}
			if (prop->parent) {
				/* carried by a character (a hidden copy on Rescue's medlab guard): off him
				 * first. The pickup below unlists it before detaching, which would
				 * cut the character off from everything else he carries, never dropped.
				 * The same steps as the game's own give_object_to_chr to a player */
				objDetach(prop);
				objFreeEmbedmentOrProjectile(prop);
				propActivate(prop);
			}
			g_Vars.in_cutscene = true;   /* no pickup sound: you already had it */
			op = propPickupByPlayer(prop, false);
			g_Vars.in_cutscene = cutscene;
			if (obj->type == OBJTYPE_WEAPON && (obj->hidden & OBJHFLAG_HASTEXTOVERRIDE)
					&& ((struct weaponobj *)obj)->weaponnum > WEAPON_PSYCHOSISGUN) {
				/* this level's own gadget has an inventory entry of its own (the
				 * alien medpack): not twice */
				struct invitem *item = invFindSingleWeapon(((struct weaponobj *)obj)->weaponnum);
				if (item) {
					invRemoveItem(item);
				}
			}
			propExecuteTickOperation(prop, op);
#ifndef PLATFORM_N64
			if (getenv("PD_RANDO_GIVELOG")) {   /* test: where each handed-over object ended up */
				RLOG("GIVELOG cmd %d type %d tag-holder %s op %d", s_giveIdx[i], obj->type,
						prop->parent == g_Vars.currentplayer->prop ? "player" : prop->parent ? "someone else" : "nobody", op);
			}
#endif
		}
	}

	for (i = 0; i < ARRAYCOUNT(ammo); i++) {
		g_Vars.currentplayer->ammoheldarr[i] = ammo[i];
	}

	for (i = 0; i < s_numitems && (s_seedflags & SETTING_SHOW_HANDOVER); i++) {   /* (a gadget, not handed over: itemGadget) */
		if (s_items[i].homestage == g_Vars.stagenum && s_items[i].modelnum == MODEL_TARGETAMP && found(i)) {
			char text[64];
			snprintf(text, sizeof(text), "Picked up %s.\n", s_items[i].name);
			announce(text);
		}
	}

	RLOG("handed over %d of this level's own items found elsewhere", s_numgive);
	for (i = 0; i < s_numlocks; i++) {
		if (s_locks[i].stage == g_Vars.stagenum && s_locks[i].item < s_numitems && found(s_locks[i].item)) {
			RLOG("extra lock key: %s", invHasKeyFlags(1u << s_locks[i].bit) ? "in your inventory" : "MISSING");
		}
	}
	s_givePending = 0;
}

/* One of the run's levels, played alone (not the Institute, co-op or multiplayer). */
static s32 randoCarries(void)
{
	return randoActive() && s_seedLoaded && !g_Vars.normmplayerisrunning
		&& g_Vars.coopplayernum < 0 && g_Vars.antiplayernum < 0
		&& soloIndexOfStage(g_Vars.stagenum) >= 0;
}

s32 randoSkipIntroLoadout(void)
{
	return randoActive() && s_seedLoaded && !g_Vars.normmplayerisrunning && soloIndexOfStage(g_Vars.stagenum) >= 0;
}

/* The Duel sets your health itself (a hit kills you): what you carry is left
 * alone there. (Maian SOS's half health isn't used: you keep your own.) */
static s32 ownHealth(s32 soloindex)
{
	return g_SoloStages[soloindex].stagenum == STAGE_DUEL;
}

/* ------------------------------------------------------------ mines and bugs */

/* (s_scriptHad: this visit you had some of what the level's script counts) */

/* is a thrown weaponnum stuck to this level's tagged object? (as the script command checks it) */
static s32 thrownOn(s32 weaponnum, s32 tagnum)
{
	struct defaultobj *obj = objFindByTagId(tagnum);
	struct prop *prop = obj && obj->prop ? obj->prop->child : NULL;

	for (; prop; prop = prop->next) {
		if (prop->type == PROPTYPE_WEAPON && prop->weapon->weaponnum == weaponnum && !randoWants(&prop->weapon->base)) {
			return 1;
		}
	}
	return 0;
}

/* a timed mine lying or stuck close to the tagged object */
static s32 mineNear(s32 tagnum)
{
	struct defaultobj *obj = objFindByTagId(tagnum);
	struct prop *prop = g_Vars.activeprops;

	if (!obj || !obj->prop) {
		return 0;
	}
	for (; prop; prop = prop->next) {
		if (prop->type == PROPTYPE_WEAPON && prop->weapon->weaponnum == WEAPON_TIMEDMINE && prop->weapon->timer240 >= 0) {
			f32 x = prop->pos.x - obj->prop->pos.x;
			f32 y = prop->pos.y - obj->prop->pos.y;
			f32 z = prop->pos.z - obj->prop->pos.z;
			if (x * x + y * y + z * z < 250 * 250) {
				return 1;
			}
		}
	}
	return thrownOn(WEAPON_TIMEDMINE, tagnum);
}

/* Four levels wait until you're out of mines (or bugs) to see that you threw
 * one: the original game gives you exactly as many as you need. You may carry
 * more, and the bugs of three levels share one counter. So there the count is 0
 * once one is where it belongs, and as long as you still have some it's plenty.
 * Really out of them: 0, unless you haven't had any here yet. */
s32 randoScriptAmmo(s32 ammotype, s32 have)
{
	static const u8 hubs[] = { 0x02, 0x27, 0x28, 0x29, 0x2a };   /* setuprit.c OBJ_COMMSHUB1-5 */
	s32 placed = 0, i;

	if (!randoCarries()) {
		return have;
	}
#ifndef PLATFORM_N64
	if (getenv("PD_RANDO_MINECHECK") && getenv("PD_RANDO_MINECHECK")[0] == '0') {
		return have;
	}
#endif
	if (g_Vars.stagenum == STAGE_CHICAGO && ammotype == AMMOTYPE_REMOTE_MINE) {
		placed = thrownOn(WEAPON_REMOTEMINE, 0x08) || thrownOn(WEAPON_REMOTEMINE, 0x09);   /* the fire doors */
	} else if (g_Vars.stagenum == STAGE_CHICAGO && ammotype == AMMOTYPE_BUG) {
		placed = thrownOn(WEAPON_TRACERBUG, 0x0c);   /* the limo */
	} else if (g_Vars.stagenum == STAGE_INFILTRATION && ammotype == AMMOTYPE_BUG) {
		placed = thrownOn(WEAPON_COMMSRIDER, 0x07);   /* the antenna */
	} else if (g_Vars.stagenum == STAGE_SKEDARRUINS && ammotype == AMMOTYPE_BUG) {
		for (i = 0; i < 3; i++) {   /* a pillar that isn't marked yet */
			placed |= !(g_StageFlags & (0x00000100 << i)) && thrownOn(WEAPON_TARGETAMPLIFIER, 0x01 + i);
		}
	} else if (g_Vars.stagenum == STAGE_AIRFORCEONE && ammotype == AMMOTYPE_TIMED_MINE) {
		if (g_StageFlags & 0x00800000) {   /* the UFO is attached (a script flag) */
			for (i = 0; i < ARRAYCOUNT(hubs); i++) {
				placed |= mineNear(hubs[i]);
			}
		}
	} else {
		return have;
	}

	if (have > 0) {
		s_scriptHad = 1;
		return placed ? 0 : 100;
	}
	return s_scriptHad ? 0 : 100;
}

static s32 ammoTypeOf(s32 weaponnum, s32 func)
{
	struct weapon *w = weaponFindById(weaponnum);
	s32 type = w && w->ammos[func] ? w->ammos[func]->type : 0;

	return type > 0 && type < CARRY_AMMO && type < ARRAYCOUNT(g_Vars.currentplayer->ammoheldarr) ? type : 0;
}

static void ammoAtLeast(s32 type, s32 want)
{
	if (type > 0 && g_Vars.currentplayer->ammoheldarr[type] < want) {
		bgunSetAmmoQuantity(type, want);
	}
}

/* two clips, the amount a gun starts the run with */
static void starterAmmo(s32 weaponnum)
{
	struct weapon *w = weaponFindById(weaponnum);

	if (ammoTypeOf(weaponnum, 0)) {
		s32 want = w->ammos[0]->clipsize * 2;
		ammoAtLeast(w->ammos[0]->type, want < 3 ? 3 : want);
	}
}

/* The weapons that blow things up (randomizer/items.py EXPLOSIVE) and the function that does. */
static const u8 s_explosives[][3] = {   /* weapon, function, rounds */
	{ WEAPON_GRENADE, 0, 1 }, { WEAPON_REMOTEMINE, 0, 1 }, { WEAPON_TIMEDMINE, 0, 1 }, { WEAPON_PROXIMITYMINE, 0, 1 },
	{ WEAPON_ROCKETLAUNCHER, 0, 1 }, { WEAPON_DEVASTATOR, 0, 1 }, { WEAPON_SLAYER, 0, 1 },
	{ WEAPON_SUPERDRAGON, 1, 1 }, { WEAPON_PHOENIX, 0, 8 },
};

/* The gun an item puts in your inventory, or -1. Skedar Ruins' target amplifiers
 * are an object: the original level hands it over by script and the 3 charges
 * (bug ammo) come with its start loadout, which a run replaces. Found anywhere,
 * they're a gadget like the ECM mines. */
static s32 itemGadget(const struct randoitem *it)
{
	if (it->kind != RKIND_ITEM) {
		return -1;
	}
	if (it->objtype == OBJTYPE_WEAPON) {
		return it->weaponnum;
	}
	return it->modelnum == MODEL_TARGETAMP ? WEAPON_TARGETAMPLIFIER : -1;
}

/* What a level's objectives use up comes back when you enter it, however many
 * you spent elsewhere: otherwise a wasted mine would end the run. */
static void topUp(void)
{
	s32 stagenum = g_Vars.stagenum;
	s32 i, k;

	for (k = 0; k < s_numitems; k++) {   /* gadgets: ECM mines, target amplifiers... */
		s32 w = itemGadget(&s_items[k]);
		if (found(k) && w >= CARRY_GUNS && w != WEAPON_CLOAKINGDEVICE) {
			starterAmmo(w);
		}
	}
	if ((stagenum == STAGE_CHICAGO || stagenum == STAGE_G5BUILDING) && invHasSingleWeaponExcAllGuns(WEAPON_REMOTEMINE)) {
		ammoAtLeast(AMMOTYPE_REMOTE_MINE, stagenum == STAGE_CHICAGO ? 2 : 1);   /* (Chicago's dumpster may take one) */
	}
	if (stagenum == STAGE_AIRFORCEONE && invHasSingleWeaponExcAllGuns(WEAPON_TIMEDMINE)) {
		ammoAtLeast(AMMOTYPE_TIMED_MINE, 1);
	}
	if (stagenum == STAGE_DEEPSEA && invHasSingleWeaponExcAllGuns(WEAPON_FARSIGHT)) {
		ammoAtLeast(AMMOTYPE_FARSIGHT, 8);
	}
	if (stagenum == STAGE_EXTRACTION || stagenum == STAGE_CHICAGO) {   /* the office wall, the dumpster */
		for (i = 0; i < ARRAYCOUNT(s_explosives); i++) {
			if (invHasSingleWeaponExcAllGuns(s_explosives[i][0])) {
				ammoAtLeast(ammoTypeOf(s_explosives[i][0], s_explosives[i][1]), s_explosives[i][2]);
			}
		}
	}
}

/* can this gun be drawn and fired? */
static s32 usable(s32 weaponnum)
{
	s32 type;

	if (weaponnum < WEAPON_FALCON2 || weaponnum >= CARRY_GUNS || weaponnum == WEAPON_COMBATBOOST
			|| !invHasSingleWeaponExcAllGuns(weaponnum)) {
		return 0;
	}
	type = ammoTypeOf(weaponnum, 0);
	return type == 0 || g_Vars.currentplayer->ammoheldarr[type] > 0;
}

/* Instead of the level's start loadout: what you carry. Returns 1 when it chose
 * the gun in hand (right / left). */
s32 randoGiveLoadout(s32 *right, s32 *left)
{
	s32 k;

	if (!randoSkipIntroLoadout()) {
		return 0;
	}

	for (k = WEAPON_FALCON2; k < CARRY_GUNS; k++) {
		if (bitGet(s_carry.weapons, k)) {
			modelmgrLoadProjectileModeldefs(k);
			invGiveSingleWeapon(k);
		}
		if (bitGet(s_carry.duals, k)) {
			invGiveDoubleWeapon(k, k);
		}
	}
	for (k = 0; k < s_numloadout; k++) {
		modelmgrLoadProjectileModeldefs(s_loadout[k]);
		invGiveSingleWeapon(s_loadout[k]);
	}
	for (k = 0; k < s_numitems; k++) {
		s32 w = itemGadget(&s_items[k]);
		if (found(k) && w > 0) {
			modelmgrLoadProjectileModeldefs(w);
			invGiveSingleWeapon(w);
		}
	}

	if (s_carry.valid) {
		for (k = 1; k < CARRY_AMMO && k < ARRAYCOUNT(g_Vars.currentplayer->ammoheldarr); k++) {
			g_Vars.currentplayer->ammoheldarr[k] = s_carry.ammo[k];   /* (loaded rounds included: may top the limit) */
		}
	} else {
		/* the run starts (or its save is from before ammo was kept) */
		s_carry.health = 1;
		s_carry.shield = 0;
		for (k = 0; k < s_numloadout; k++) {
			starterAmmo(s_loadout[k]);
		}
		for (k = 0; k < s_numitems; k++) {
			if (found(k) && s_items[k].kind == RKIND_ITEM && s_items[k].objtype == OBJTYPE_WEAPON) {
				starterAmmo(s_items[k].weaponnum);
			}
		}
	}
	for (k = 0; k < CARRY_AMMO; k++) {
		s_entryAmmo[k] = k < ARRAYCOUNT(g_Vars.currentplayer->ammoheldarr) ? g_Vars.currentplayer->ammoheldarr[k] : 0;
	}
	topUp();

	/* the gun you held, else the first that can fire (start weapons first) */
	*left = WEAPON_NONE;
	if (s_carry.valid && (s_carry.held[0] == WEAPON_UNARMED || usable(s_carry.held[0]))) {
		*right = s_carry.held[0];
		if (s_carry.held[1] == s_carry.held[0] && s_carry.held[0] >= WEAPON_FALCON2 && bitGet(s_carry.duals, s_carry.held[0])) {
			*left = s_carry.held[1];
		}
	} else {
		*right = WEAPON_UNARMED;
		for (k = s_numloadout - 1; k >= 0; k--) {
			if (usable(s_loadout[k])) {
				*right = s_loadout[k];
			}
		}
		for (k = WEAPON_FALCON2; k < WEAPON_COMBATBOOST && *right == WEAPON_UNARMED; k++) {
			if (usable(k)) {
				*right = k;
			}
		}
	}
	if (*right == WEAPON_UNARMED) {
		*left = WEAPON_NONE;
	}

	return 1;
}

/* lv.c: the player exists and stands at the start */
void randoPlayerReady(void)
{
	if (s_visit < 0 || !randoCarries()) {
		return;
	}
	if (!ownHealth(s_visit)) {
		g_Vars.currentplayer->bondhealth = s_carry.health;
		g_Vars.currentplayer->oldhealth = s_carry.health;
		g_Vars.currentplayer->apparenthealth = s_carry.health;
		playerSetShieldFrac(s_carry.shield);
		g_Vars.currentplayer->oldarmour = s_carry.shield;
		g_Vars.currentplayer->apparentarmour = s_carry.shield;
	}
	s_playerReady = 1;
	inventoryLog("carried in");
}

s32 randoHasEyespy(void)
{
	return randoSkipIntroLoadout() && invHasSingleWeaponExcAllGuns(WEAPON_EYESPY);
}

/* invInit: room for everything a run can hold (the game's own levels never need more than 30 slots) */
s32 randoInventorySlots(void)
{
	return randoActive() && s_seedLoaded && !g_Vars.normmplayerisrunning ? 110 : 0;
}

/* "weapons 2 10 | ammo 1:21 4:30 | holding 10 | health 75% shield 0%" */
static void inventoryLog(const char *what)
{
#ifndef PLATFORM_N64
	char line[400];
	s32 i, n = 0;

	for (i = WEAPON_FALCON2; i < WEAPON_SUITCASE && n < 180; i++) {
		if (invHasSingleWeaponExcAllGuns(i)) {
			n += snprintf(line + n, sizeof(line) - n, " %d%s", i,
					i < CARRY_GUNS && invHasDoubleWeaponExcAllGuns(i, i) ? "x2" : "");
		}
	}
	n += snprintf(line + n, sizeof(line) - n, " | ammo");
	for (i = 1; i < ARRAYCOUNT(g_Vars.currentplayer->ammoheldarr) && n < 360; i++) {
		if (bgunGetAmmoCount(i) > 0) {
			n += snprintf(line + n, sizeof(line) - n, " %d:%d", i, bgunGetAmmoCount(i));
		}
	}
	runLog("    %s: weapons%s | holding %d/%d | health %d%% shield %d%%", what, line, g_DefaultWeapons[HAND_RIGHT],
			g_DefaultWeapons[HAND_LEFT], (s32)(g_Vars.currentplayer->bondhealth * 100 + 0.5f),
			(s32)(playerGetShieldFrac() * 100 + 0.5f));
#endif
}

/* ------------------------------------------------------------ keeping it */

static void snapshot(void)
{
	struct player *player = g_Vars.currentplayer;
	s32 i, right, left;

	s_snap.weapons[0] = s_snap.weapons[1] = s_snap.duals[0] = s_snap.duals[1] = 0;
	for (i = WEAPON_FALCON2; i < CARRY_GUNS; i++) {
		if (invHasSingleWeaponExcAllGuns(i)) {
			bitSet(s_snap.weapons, i);
		}
		if (invHasDoubleWeaponExcAllGuns(i, i)) {
			bitSet(s_snap.duals, i);
		}
	}
	for (i = 1; i < CARRY_AMMO; i++) {
		s_snap.ammo[i] = i < ARRAYCOUNT(player->ammoheldarr) ? bgunGetAmmoCount(i) : 0;
	}
	s_snap.health = player->bondhealth;
	s_snap.shield = playerGetShieldFrac();

	/* The gun in hand while you're in control. Not a gadget (the gun from
	 * before it is kept), not on the hoverbike or pushing a crate (the game
	 * puts the gun away), not in a cutscene. Mid-switch: the one being drawn. */
	if (!s_snapValid) {
		s_snap.held[0] = g_DefaultWeapons[HAND_RIGHT];
		s_snap.held[1] = g_DefaultWeapons[HAND_LEFT];
	}
	right = bgunGetSwitchToWeapon(HAND_RIGHT);
	left = bgunGetSwitchToWeapon(HAND_LEFT);
	if (g_Vars.tickmode == TICKMODE_NORMAL && !g_Vars.in_cutscene && player->bondmovemode == MOVEMODE_WALK
			&& right >= WEAPON_UNARMED && right < CARRY_GUNS && right != WEAPON_COMBATBOOST) {
		s_snap.held[0] = right;
		s_snap.held[1] = left == right && right > WEAPON_UNARMED ? left : 0;
	}
	s_snapValid = 1;
}

static void commit(s32 withhealth)
{
	s32 i;

	if (!s_snapValid) {
		return;
	}
	if (!s_carry.valid) {
		s_carry.health = 1;
		s_carry.shield = 0;
	}
	s_carry.valid = 1;

	/* weapons only ever add up: one a level took away stays yours */
	for (i = 0; i < 2; i++) {
		s_carry.weapons[i] |= s_snap.weapons[i];
		s_carry.duals[i] |= s_snap.duals[i];
	}
	for (i = 0; i < CARRY_AMMO; i++) {
		s_carry.ammo[i] = s_snap.ammo[i];
		if ((s_seedflags & SETTING_KEEP_AMMO) && !s_completed && s_carry.ammo[i] < s_entryAmmo[i]) {
			s_carry.ammo[i] = s_entryAmmo[i];
		}
	}
	s_carry.held[0] = s_snap.held[0];
	s_carry.held[1] = s_snap.held[1];

	if (withhealth && s_visit >= 0 && !ownHealth(s_visit)) {
		s_carry.health = s_snap.health > 0.01f ? s_snap.health : 0.01f;
		s_carry.shield = s_snap.shield;
	}
}

/* The level is left: completed, aborted, died, or the game was closed. */
static void visitLeave(void)
{
	s32 visit = s_visit;

	commit(s_completed || !s_died);
	s_visit = -1;
	saveWrite();
	runLog("<-- Leave %s: %s [%d s]", s_stagenames[visit], s_completed ? "COMPLETED"
			: s_died ? "died (health and shield as they were on entry)" : "left without completing (health and shield kept)",
			s_visitsecs);
	runLog("    kept: health %d%% shield %d%%, holding %d/%d", (s32)(s_carry.health * 100 + 0.5f),
			(s32)(s_carry.shield * 100 + 0.5f), s_carry.held[0], s_carry.held[1]);
	s_snapValid = s_playerReady = 0;
}

/* Ammo that comes with an item you find is yours even when the rest is given
 * back (SETTING_KEEP_AMMO). The pickup adds it right after randoOnPickup, so
 * it's counted on the next frame. */
static void findAmmoStart(void)
{
	s32 i;

	if (!s_findPending) {
		for (i = 1; i < ARRAYCOUNT(g_Vars.currentplayer->ammoheldarr); i++) {
			s_findFrom[i] = bgunGetAmmoCount(i);
		}
		s_findPending = 1;
	}
}

static void findAmmoTick(void)
{
	s32 i;

	if (s_findPending) {
		s_findPending = 0;
		for (i = 1; i < ARRAYCOUNT(g_Vars.currentplayer->ammoheldarr); i++) {
			s32 gained = bgunGetAmmoCount(i) - s_findFrom[i];
			if (gained > 0) {
				s_entryAmmo[i] += gained;
			}
		}
	}
}

static void carryTick(void)
{
	static s32 frames, waspaused;
	struct carry before;
	s32 pausing = lvIsPaused() && !waspaused;   /* saved or left from the pause menu: nothing may be missing */

	waspaused = lvIsPaused();
	if (s_visit < 0 || !s_playerReady || (g_Vars.lvupdate240 <= 0 && !pausing) || !g_Vars.currentplayer
			|| !g_Vars.currentplayer->prop || !g_Vars.currentplayer->prop->chr) {
		return;
	}
	if (g_Vars.currentplayer->isdead && !s_died && !s_completed) {
		s_died = 1;
		runLog("    DIED on %s", s_stagenames[s_visit]);
	}
	findAmmoTick();
	if (s_completed || s_givePending || (++frames % 15 != 0 && !pausing)) {
		return;
	}
	s_visitsecs = playerGetMissionTime() / 60;
	snapshot();
	before = s_carry;
	commit(0);
#ifndef PLATFORM_N64
	if (memcmp(&before, &s_carry, sizeof(before)) != 0) {
		saveWrite();
	}
#endif   /* (N64: saveTick) */
}

s32 randoJpAutoAim(void)
{
	return s_seedLoaded && (s_seedflags & SETTING_JP_AUTOAIM) && !g_Vars.normmplayerisrunning;
}

/* How far out the FarSight's x-ray view sits, unzoomed (500 in the original). It
 * grows with the zoom and shrinks with the picture's height: from the platforms
 * before Deep Sea's last portal, only the PAL version's full screen (266 lines)
 * reaches the two canisters of the megaweapon. Here every screen size does. */
f32 randoFarsightDist(void)
{
	f32 height = camGetScreenHeight();

	if (s_seedLoaded && g_Vars.stagenum == STAGE_DEEPSEA && !g_Vars.normmplayerisrunning && height > 0 && height < 266) {
		return 500.0f * 266.0f / height;
	}
	return 500.0f;
}

/* Best time of a level in this seed, in seconds (0: not beaten); -1: not a randomizer game. */
s32 randoBestTime(s32 stageindex, s32 difficulty)
{
	if (!randoMissionListAll() || stageindex < 0 || stageindex >= CARRY_STAGES) {
		return -1;
	}
	return difficulty == seedMenuDifficulty() ? s_carry.best[stageindex] : 0;
}

/* propPickupByPlayer: one of the randomized pickups? Returns 1 when it showed
 * its own message (the game's is then skipped). */
/* An item of the shuffle you haven't found yet: a gun you have with its ammo
 * full is picked up all the same, and a mine or bug hidden in the level isn't
 * one you threw (the level scripts look for any copy). */
s32 randoWants(struct defaultobj *obj)
{
	s32 i;

	if (s_seedLoaded && !g_Vars.normmplayerisrunning) {
		for (i = 0; i < s_numtrack; i++) {
			if (s_trackObj[i] == obj) {
				return !found(s_trackItem[i]);
			}
		}
	}
	return 0;
}

/* The level scripts look for a thrown mine or bug by finding any copy of it: not
 * one still hidden, nor one you carry (some pickups stay attached to you). */
s32 randoNotThrown(struct defaultobj *obj)
{
	if (randoWants(obj)) {
		return 1;
	}
	return s_seedLoaded && !g_Vars.normmplayerisrunning && obj->prop && obj->prop->parent
		&& obj->prop->parent->type == PROPTYPE_PLAYER;
}

/* An "Objective completed" takes the place of a waiting message when the list is
 * full: if that was the one for an item you found, it's sent again. */
static void sayTick(void)
{
	s32 i;

	for (i = 0; i < g_NumHudMessages; i++) {
		if (g_HudMessages[i].state != HUDMSGSTATE_FREE && g_HudMessages[i].id == s_sayId) {
			if (g_HudMessages[i].state != HUDMSGSTATE_QUEUED) {
				s_sayId = -1;   /* on screen */
			}
			return;
		}
	}
	s_sayId = -1;
	if (s_numsay < MAX_SAY) {
		for (i = s_numsay++; i > 0; i--) {
			s_say[i] = s_say[i - 1];
		}
		s_say[0] = s_sayItem;
	}
}

/* "Picked up ...": the game drops a message when its list of 8 is full (a pile of
 * guns and ammo fills it), and shows none in a cutscene. The one for an item you
 * found waits until it can be shown, goes before the game's own waiting ones and
 * stays a little longer. */
#define HUDMSGFLAG_FOUND 0x40   /* (not one of the game's flags) */
#define FOUND_SHOWN      180    /* 60ths of a second; the game's pickups: 80 */

static void foundMessage(s32 k)
{
	char text[64];
	s32 i, id = g_NextHudMessageId;
	struct hudmessage *mine = NULL, *first = NULL, *last = NULL;

	for (i = 0; i < g_NumHudMessages; i++) {
		struct hudmessage *msg = &g_HudMessages[i];

		if (msg->state == HUDMSGSTATE_FREE) {
			break;
		}
		if (msg->state == HUDMSGSTATE_QUEUED && msg->type == HUDMSGTYPE_DEFAULT && !(msg->flags & HUDMSGFLAG_FOUND)
				&& (last == NULL || msg->id > last->id)) {
			last = msg;
		}
	}
	if (i == g_NumHudMessages) {
		if (last == NULL) {
			return;   /* full of others: try again next time */
		}
		last->state = HUDMSGSTATE_FREE;
	}

	if (k == SAY_NOTHING) {
		snprintf(text, sizeof(text), "Elvis has nothing for you.\n");
	} else {
		snprintf(text, sizeof(text), k & SAY_AGAIN ? "Already found: %s.\n" : "Picked up %s.\n", s_items[k & ~SAY_AGAIN].name);
	}
	hudmsgCreateWithFlags(text, HUDMSGTYPE_DEFAULT, HUDMSGFLAG_ONLYIFALIVE | HUDMSGFLAG_ALLOWDUPES | HUDMSGFLAG_FOUND);

	for (i = 0; i < g_NumHudMessages; i++) {
		struct hudmessage *msg = &g_HudMessages[i];

		if (msg->state == HUDMSGSTATE_QUEUED && msg->type == HUDMSGTYPE_DEFAULT) {
			if (msg->id == id) {
				mine = msg;
			} else if (!(msg->flags & HUDMSGFLAG_FOUND) && (first == NULL || msg->id < first->id)) {
				first = msg;
			}
		}
	}
	if (mine) {
		mine->showduration = TICKS(FOUND_SHOWN);
		s_sayItem = k;
		if (first) {   /* they're shown in the order of their ids */
			mine->id = first->id;
			first->id = id;
		}
		s_sayId = mine->id;
		s_numsay--;
		for (i = 0; i < s_numsay; i++) {
			s_say[i] = s_say[i + 1];
		}
	}
}

/* aiGiveObjectToChr, to the player: there's no such object. You found what this
 * character had on an earlier visit: say so, the script talks as if you got it. */
void randoGivesNothing(s32 tagnum)
{
	s32 i;

	if (!s_seedLoaded || g_Vars.normmplayerisrunning) {
		return;
	}
	for (i = 0; i < s_numgivetag; i++) {
		if (s_giveTag[i] == tagnum && found(s_giveTagItem[i]) && s_numsay < MAX_SAY) {
			s_say[s_numsay++] = s_giveTagItem[i] | SAY_AGAIN;
			return;
		}
	}
	/* the shuffle left his place empty ("anywhere") */
	if ((g_Vars.stagenum == STAGE_ATTACKSHIP || g_Vars.stagenum == STAGE_CRASHSITE || g_Vars.stagenum == STAGE_DEEPSEA)
			&& g_Vars.chrdata && g_Vars.chrdata->chrnum == CHRNUM_ELVIS && s_numsay < MAX_SAY) {
		s_say[s_numsay++] = SAY_NOTHING;
	}
}

s32 randoOnPickup(struct defaultobj *obj, s32 showhudmsg)
{
	s32 i;

	if (!s_seedLoaded || g_Vars.normmplayerisrunning) {
		return 0;
	}

	for (i = 0; i < s_numtrack; i++) {
		if (s_trackObj[i] == obj) {
			s32 k = s_trackItem[i];
			s32 wasfound = found(k);
			s_found[k >> 5] |= 1u << (k & 31);
			s_trackObj[i] = NULL;
			if (!wasfound && s_items[k].objtype != OBJTYPE_WEAPON && itemGadget(&s_items[k]) > 0) {
				/* the target amplifiers: in your inventory from now on, with their charges */
				modelmgrLoadProjectileModeldefs(itemGadget(&s_items[k]));
				invGiveSingleWeapon(itemGadget(&s_items[k]));
				starterAmmo(itemGadget(&s_items[k]));
			}
			if (!wasfound && itemGadget(&s_items[k]) == WEAPON_ECMMINE) {
				ammoAtLeast(AMMOTYPE_ECM_MINE, 2);   /* (+ the one picked up) Defection needs two, else it says you wasted them */
			}
			if (!wasfound) {
				findAmmoStart();
#ifndef PLATFORM_N64
				saveWrite();   /* (N64: on pause, or when the level is left: saveTick) */
#endif
				runLog("    FOUND item #%d on %s: %s [run %d s]", k, s_visit >= 0 ? s_stagenames[s_visit] : "?",
						s_items[k].name, runSeconds());
			} else if (s_items[k].objtype == OBJTYPE_SHIELD) {
				runLog("    picked up #%d on %s again (respawned armor)", k, s_visit >= 0 ? s_stagenames[s_visit] : "?");
			}
			if (!wasfound && s_numsay < MAX_SAY) {
				s_say[s_numsay++] = k;   /* shown by randoTick */
				return 1;
			}
			if (showhudmsg) {
				static char text[64];
				snprintf(text, sizeof(text), "Picked up %s.\n", s_items[k].name);
				hudmsgCreateWithFlags(text, HUDMSGTYPE_DEFAULT, HUDMSGFLAG_ONLYIFALIVE | HUDMSGFLAG_ALLOWDUPES);
				return 1;
			}
			return 0;
		}
	}

	return 0;
}

#ifdef PLATFORM_N64
/* A few seconds into play: without the save chip say so once (nothing found
 * would survive switching off); test ROMs log that the level runs. */
static void n64StartCheck(void)
{
	static s32 told;

	if (!s_seedLoaded || s_visit < 0 || !s_playerReady || g_Vars.lvframe60 < 300) {
		return;
	}
	if (!told && !eepReady()) {
		hudmsgCreateWithFlags("No 16K EEPROM: progress can't be saved.\n", HUDMSGTYPE_DEFAULT, HUDMSGFLAG_ALLOWDUPES);
	}
	told = 1;
	if ((s_romflags & ROMFLAG_LOG) && s_checkedVisit != s_visit) {
		s_checkedVisit = s_visit;
		RLOG("check: 5 s of play on %s, %d bytes of the level pool free", s_stagenames[s_visit],
				(s32)mempGetPoolFree(MEMPOOL_STAGE, MEMBANK_EXPANSION));
	}
}

/* main.c, test ROMs: the level to boot into instead of the title */
void randoBootStage(s32 *stagenum)
{
	randoActive();
	if (s_romflags & ROMFLAG_BOOT) {
		const u8 *p = romBytes(0, 0x20);
		*stagenum = p[12];
		g_MissionConfig.stagenum = p[12];
		g_MissionConfig.difficulty = p[13];
		g_MissionConfig.stageindex = soloIndexOfStage(p[12]);
		lvSetDifficulty(p[13]);
	}
}

s32 randoTimerWanted(void) { return (s_romflags & ROMFLAG_TIMER) != 0; }

/* gamefileLoadDefaults, a new agent: the launcher's N64 settings (n64rom.py
 * settings_bytes: at 0x10 "S", control style, u16 on/off bits) */
void randoDefaultSettings(struct gamefile *file)
{
	static const u8 flags[] = {
		GAMEFILEFLAG_P1_FORWARDPITCH, GAMEFILEFLAG_P1_AUTOAIM, GAMEFILEFLAG_P1_AIMCONTROL, GAMEFILEFLAG_P1_SIGHTONSCREEN,
		GAMEFILEFLAG_P1_LOOKAHEAD, GAMEFILEFLAG_P1_AMMOONSCREEN, GAMEFILEFLAG_P1_HEADROLL, GAMEFILEFLAG_P1_SHOWGUNFUNCTION,
		GAMEFILEFLAG_P1_ALWAYSSHOWTARGET, GAMEFILEFLAG_P1_SHOWZOOMRANGE, GAMEFILEFLAG_P1_SHOWMISSIONTIME,
		GAMEFILEFLAG_SCREENSIZE_WIDE, GAMEFILEFLAG_SCREENSIZE_CINEMA, GAMEFILEFLAG_SCREENRATIO, GAMEFILEFLAG_HIRES,
	};
	const u8 *p;
	u32 bits;
	s32 i;

	if (!randoActive()) {
		return;
	}
	p = romBytes(0x10, 16);
	if (p[0] != 'S') {
		return;
	}
	bits = ((u32)p[2] << 8) | p[3];
	optionsSetControlMode(4, p[1]);   /* player 1's, as gamefileLoadDefaults has it */
	for (i = 0; i < ARRAYCOUNT(flags); i++) {
		pakSetBitflag(flags[i], file->flags, (bits >> i) & 1);
	}
}
#endif

void randoTick(void)
{
#ifndef PLATFORM_N64
	{
		/* data: dump the level a second into play (everything exists by then) */
		const char *dump = getenv("PD_RANDO_SPOTDUMP");
		if (dump && dump[0] >= '1' && dump[0] <= '3' && g_Vars.lvframenum > 60 && g_Vars.currentplayer && g_Vars.currentplayer->prop
				&& g_Vars.stagenum < STAGE_TITLE) {
			spotDump(g_Vars.stagenum);
		}
		if (getenv("PD_RANDO_PADCHECK") && g_Vars.lvframenum > 60 && g_Vars.currentplayer && g_Vars.currentplayer->prop) {
			padCheck(getenv("PD_RANDO_PADCHECK"));
		}
		if (getenv("PD_RANDO_FACECHECK") && g_Vars.lvframenum > 60 && g_Vars.currentplayer && g_Vars.currentplayer->prop) {
			faceCheck(getenv("PD_RANDO_FACECHECK"));
		}
		if (getenv("PD_RANDO_GIVECHECK") && g_Vars.lvframenum > 60 && g_Vars.currentplayer && g_Vars.currentplayer->prop) {
			giveCheck(getenv("PD_RANDO_GIVECHECK"));
		}
		if (getenv("PD_RANDO_MINECHECK") && g_Vars.lvframenum > 60 && g_Vars.currentplayer && g_Vars.currentplayer->prop) {
			mineCheck();
		}
		if (getenv("PD_RANDO_DROPCHECK") && g_Vars.lvframenum > 60 && g_Vars.currentplayer && g_Vars.currentplayer->prop) {
			dropCheck();
		}
		if (getenv("PD_RANDO_PICKCHECK") && g_Vars.lvframenum > 60 && g_Vars.currentplayer && g_Vars.currentplayer->prop) {
			pickCheck(getenv("PD_RANDO_PICKCHECK"));
		}
	}
#endif
	if (s_sayId >= 0 && g_Vars.lvupdate240 > 0) {
		sayTick();
	}
	if (s_nextannounce < s_numannounce && s_numsay == 0 && s_sayId < 0 && g_Vars.lvupdate240 > 0
			&& g_Vars.tickmode != TICKMODE_CUTSCENE && g_Vars.currentplayer && !g_Vars.currentplayer->isdead) {
		announceTick();
	}
	if (s_numsay > 0 && s_sayId < 0 && g_Vars.lvupdate240 > 0 && g_Vars.tickmode != TICKMODE_CUTSCENE && g_Vars.currentplayer
			&& !g_Vars.currentplayer->isdead) {
		foundMessage(s_say[0]);
	}
	if (s_givePending && g_Vars.lvupdate240 > 0 && g_Vars.currentplayer && !g_Vars.normmplayerisrunning) {
		giveOwnItems();
	}
	if (g_Vars.lvupdate240 > 0 && g_Vars.currentplayer) {
		g5BackupTick();
	}
	carryTick();

#ifdef PLATFORM_N64
	saveTick();
	n64StartCheck();
#endif
#ifndef PLATFORM_N64
	{
		/* test: PD_RANDO_TESTCARRY=<stage> (hex). Two visits, then Defection: changes
		 * what you carry, leaves; loses some and dies, leaves; the log shows what was kept. */
		static s32 ticks, leg, laststage;
		const char *t = getenv("PD_RANDO_TESTCARRY");
		if (t && s_playerReady && g_Vars.lvupdate240 > 0) {
			struct player *pl = g_Vars.currentplayer;
			if (laststage != g_Vars.stagenum) {
				laststage = g_Vars.stagenum;
				ticks = 0;
				leg++;
			}
			if (g_Vars.in_cutscene || g_Vars.tickmode != TICKMODE_NORMAL) {
				g_CutsceneSkipRequested = true;
			} else {
				ticks++;
			}
			if (leg == 1 && ticks == 120) {
				pl->bondhealth = 0.5f;
				playerSetShieldFrac(0.25f);
				invGiveSingleWeapon(WEAPON_CMP150);
				invGiveDoubleWeapon(WEAPON_CMP150, WEAPON_CMP150);
				bgunSetAmmoQuantity(AMMOTYPE_SMG, 100);
				bgunEquipWeapon2(HAND_RIGHT, WEAPON_CMP150);
				bgunEquipWeapon2(HAND_LEFT, WEAPON_CMP150);
			} else if (leg == 2 && ticks == 120) {
				pl->bondhealth = 0.2f;
				bgunSetAmmoQuantity(AMMOTYPE_SMG, 5);
			} else if (leg == 2 && ticks == 300) {
				playerDie(true);
			} else if (leg == 3 && ticks == 120) {
				inventoryLog("third level");
			}
			if (ticks == 60 || ticks == 290) {
				inventoryLog("test");
			}
			if (ticks == 600) {
				if (leg == 3) {
					exit(0);
				}
				mainChangeToStage(leg == 1 ? (s32)strtol(t, NULL, 16) : STAGE_DEFECTION);
			}
		}
	}
	{
		/* test: PD_RANDO_TESTPICKUP=n collects tracked pickup n ~2 s into play; n+4: and the next 3 with it */
		static s32 frames;
		const char *t = getenv("PD_RANDO_TESTPICKUP");
		if (t && strchr(t, '+') && g_Vars.tickmode == TICKMODE_CUTSCENE) {
			g_CutsceneSkipRequested = true;
			t = NULL;
		}
		if (t && s_numtrack > 0 && g_Vars.lvupdate240 > 0 && ++frames == 120) {
			s32 n = atoi(t) % s_numtrack, more = strchr(t, '+') ? atoi(strchr(t, '+') + 1) : 1;
			for (; more > 0; more--, n = (n + 1) % s_numtrack) {
				if (!s_trackObj[n] || !s_trackObj[n]->prop) {
					continue;
				}
				struct prop *prop = s_trackObj[n]->prop;   /* a crate clears obj->prop when collected */
				s32 op = propPickupByPlayer(prop, true);
				propExecuteTickOperation(prop, op);
				RLOG("test pickup %d done (op %d)", n, op);
			}
		}
		if (t && (frames == 121 || frames == 300)) {
			s32 i, nw = invGetCount();
			char line[200];
			s32 m = 0;
			for (i = 0; i < nw && m < 180; i++) {
				m += snprintf(line + m, sizeof(line) - m, " %d", invGetWeaponNumByIndex(i));
			}
			RLOG("test inventory f%d: %d entries:%s | bug ammo %d", frames, nw, line, bgunGetAmmoCount(AMMOTYPE_BUG));
			{
				struct invitem *item = g_Vars.currentplayer->weapons;
				s32 guard = 0;
				while (item && guard++ < 200) {
					if (item->type == INVITEMTYPE_PROP && item->type_prop.prop && item->type_prop.prop->obj) {
						struct defaultobj *o = item->type_prop.prop->obj;
						RLOG("test   prop: proptype %d objtype %d model %d flags2 %x hidden %x", item->type_prop.prop->type, o->type,
								o->modelnum, o->flags2, o->hidden);
					} else if (item->type == INVITEMTYPE_WEAP) {
						RLOG("test   weapon %d", item->type_weap.weapon1);
					} else {
						RLOG("test   type %d", item->type);
					}
					item = item->next;
					if (item == g_Vars.currentplayer->weapons) {
						break;
					}
				}
			}
		}
		if (t && frames == (strchr(t, '+') ? 1300 : 360)) {   /* the game kept running 4 s after the pickup: quit so the log is flushed */
			RLOG("test pickup: still running, quitting");
			exit(0);
		}
	}
#endif

	if (s_kingLocked && goalMet()) {
		kingDoorsUnlock();
	}

	/* the run's first mission: the timer starts once the intro is over (the
	 * level's first frame still looks like play: the intro starts after it) */
	{
		static s32 playticks;
		if (g_Vars.lvupdate240 > 0) {
			playticks = (g_Vars.currentplayer && !g_Vars.in_cutscene && g_Vars.tickmode == TICKMODE_NORMAL
					&& g_Vars.currentplayer->cameramode == CAMERAMODE_DEFAULT) ? playticks + 1 : 0;
		}
	if (s_seedLoaded && !(s_runflags & RUN_STARTED) && playticks >= 10 && g_Vars.lvframenum > 10
			&& !g_Vars.normmplayerisrunning && soloIndexOfStage(g_Vars.stagenum) >= 0) {
		s_runflags |= RUN_STARTED;
		s_runms = 0;
		timerStart();
#ifndef PLATFORM_N64
		saveWrite();
#endif
		RLOG("run timer started (level frame %d)", g_Vars.lvframenum);
	}
	}
}

/* ------------------------------------------------------------ easy to spot */


#define GLOW_PERIOD  80                 /* 60ths of a second per pulse */
#define TINT_GOLD    ((255u << 24) | (200u << 16) | (40u << 8))
#define TINT_SAT     0xffffff00u        /* white = saturation mode, alpha 128 = unchanged */
#define SAT_GREYER   83                 /* about a third less colour */

static s32 glowItems(void) { return s_seedLoaded && !(s_seedflags & SETTING_NO_GLOW); }
static s32 greyCarriers(void) { return s_seedLoaded && !(s_seedflags & SETTING_CARRIER_SAME); }

/* 0 -> 255 -> 0 over GLOW_PERIOD */
static s32 glowWave(void)
{
	s32 t = g_Vars.lvframe60 % GLOW_PERIOD;
	return (t < GLOW_PERIOD / 2 ? t : GLOW_PERIOD - t) * 255 / (GLOW_PERIOD / 2);
}

static u32 itemTint(void) { return TINT_GOLD | (u32)(80 + glowWave() * 120 / 255); }
static u32 carrierTint(void) { return greyCarriers() ? TINT_SAT | SAT_GREYER : 0; }

/* Keys and gadgets glow: keycards, letters, clearances, objective items, mines,
 * bugs and scanners. Guns, armor and briefcases are plain to see as they are. */
static s32 glowable(const struct defaultobj *obj)
{
	if (obj->type == OBJTYPE_KEY || obj->type == OBJTYPE_BASIC) {
		return 1;
	}
	if (obj->type == OBJTYPE_WEAPON) {
		s32 w = ((const struct weaponobj *)obj)->weaponnum;
		return (w >= WEAPON_TIMEDMINE && w <= WEAPON_REMOTEMINE)
			|| (w >= WEAPON_NIGHTVISION && w <= WEAPON_NECKLACE && w != WEAPON_ROCKETLAUNCHER_34
				&& w != WEAPON_SUITCASE && w != WEAPON_BRIEFCASE);
	}
	return 0;
}

/* Items still to find on this level (and a crate holding one) pulse gold, so
 * a room can be checked from the doorway instead of walked. A guard carrying
 * one can be drawn slightly greyer (a setting), no glow, and what he carries
 * doesn't glow on him. Found from the live props every call, so it follows
 * items guards drop. */
u32 randoGlow(struct prop *prop)
{
	s32 i;

	if (!prop || g_Vars.normmplayerisrunning || !(glowItems() || greyCarriers())) {
		return 0;
	}
#ifndef PLATFORM_N64
	{
		static s32 all = -1;   /* test: PD_RANDO_GLOWALL=1 tints every object and guard */
		if (all < 0) {
			all = getenv("PD_RANDO_GLOWALL") != NULL;
		}
		if (all && (prop->type == PROPTYPE_OBJ || prop->type == PROPTYPE_WEAPON || prop->type == PROPTYPE_CHR)) {
			return prop->type == PROPTYPE_CHR ? carrierTint() : itemTint();
		}
	}
#endif
	for (i = 0; i < s_numtrack; i++) {
		struct defaultobj *obj = s_trackObj[i];
		struct prop *p = obj ? obj->prop : NULL;

		if (!p || found(s_trackItem[i])) {
			continue;
		}
		if (p == prop) {
			if (p->parent && p->parent->type == PROPTYPE_CHR) {
				return 0;   /* on a guard: he gives nothing away */
			}
			return glowItems() && glowable(obj) ? itemTint() : 0;
		}
		if (p->parent == prop) {
			if (prop->type == PROPTYPE_CHR) {
				return carrierTint();
			}
			return glowItems() && glowable(obj) ? itemTint() : 0;   /* a crate holding it */
		}
	}
	return 0;
}

/* Wrap a model in the PC renderer's tint (fast3d's grayscale extension, see
 * gfx_opengl.cpp): a colour mixes the model toward bright gold by its alpha;
 * white changes its saturation instead. N64 builds draw it unchanged. */
Gfx *randoGlowBegin(Gfx *gdl, u32 tint)
{
#ifndef PLATFORM_N64
	if (tint != 0) {
		gdl->words.w0 = (u32)G_SETINTENSITY_EXT << 24;
		gdl->words.w1 = tint;
		gdl++;
		gdl->words.w0 = (u32)G_SETGRAYSCALE_EXT << 24;
		gdl->words.w1 = 1;
		gdl++;
	}
#endif
	return gdl;
}

Gfx *randoGlowEnd(Gfx *gdl, u32 tint)
{
#ifndef PLATFORM_N64
	if (tint != 0) {
		gdl->words.w0 = (u32)G_SETGRAYSCALE_EXT << 24;
		gdl->words.w1 = 0;
		gdl++;
	}
#endif
	return gdl;
}

/* ------------------------------------------------------------ mirror mode */

/* The seed picks the mirrored levels (s_mirrormask, by solo stage index);
 * they're mirrored every time. The renderer flips everything between
 * randoMirrorBegin and randoMirrorEnd (G_MIRROR_EXT, port/fast3d/gfx_pc.cpp):
 * the world, its effects and the crosshair. The gun, the HUD and all text stay
 * as they are . Turning and strafing are flipped so left
 * is still left on screen, and so are the stereo channels. */
static s32 s_mirrorNow;

static void mirrorStageStart(s32 stagenum)
{
	s32 k = soloIndexOfStage(stagenum);
	s32 was = s_mirrorNow;

#ifndef PLATFORM_N64
	s_mirrorNow = s_seedLoaded && !g_Vars.normmplayerisrunning && k >= 0 && ((s_mirrormask >> k) & 1);
	{
		const char *force = getenv("PD_RANDO_MIRROR");   /* test: 1 forces it on, 0 off */
		if (force && !g_Vars.normmplayerisrunning && k >= 0) {
			s_mirrorNow = force[0] == '1';
		}
	}
#endif   /* the N64 draws every level as it is: only the PC renderer can flip the picture */
	if (s_mirrorNow || was) {
		RLOG("mirror mode: %s", s_mirrorNow ? "MIRRORED" : "normal");
	}
}

s32 randoMirrorOn(void)
{
	return s_mirrorNow && g_Vars.stagenum < STAGE_TITLE;
}

/* the player is playing (no menu over the game): his controls are flipped */
s32 randoMirrorInputOn(void)
{
	return randoMirrorOn() && g_Vars.currentplayer && g_Vars.currentplayer->activemenumode == AMMODE_CLOSED
		&& !g_Vars.currentplayer->menuisactive && g_Vars.lvupdate240 > 0;
}

static Gfx *mirrorCmd(Gfx *gdl, u32 on)
{
#ifndef PLATFORM_N64
	if (randoMirrorOn()) {
		gdl->words.w0 = (u32)G_MIRROR_EXT << 24;
		gdl->words.w1 = on;
		gdl++;
	}
#endif
	return gdl;
}

Gfx *randoMirrorBegin(Gfx *gdl) { return mirrorCmd(gdl, 1); }
Gfx *randoMirrorEnd(Gfx *gdl) { return mirrorCmd(gdl, 0); }

/* a screen x (in the view's own units) where the mirrored world shows it */
f32 randoMirrorX(f32 x)
{
	if (!randoMirrorOn()) {
		return x;
	}
	return 2.0f * viGetViewLeft() + viGetViewWidth() - x;
}

/* ------------------------------------------------------------ LTK / DLTK */

/* LTK and DLTK are the game's "Perfect Dark" difficulty (on Perfect Agent)
 * with fixed sliders, set at every mission start: LTK = enemy health 10% (the
 * slider's minimum), damage, accuracy and reaction speed at full; DLTK = all
 * at full. Other seeds always play without Perfect Dark mode, so a race can't
 * be made easier with the sliders. Slider 0-255: 0 = 10%, 255 = 1000%. */
static void pdModeApply(void)
{
	if (!s_seedLoaded || g_MissionConfig.iscoop || g_MissionConfig.isanti) {
		return;
	}
	if (s_difficulty == SEEDDIFF_LTK || s_difficulty == SEEDDIFF_DLTK) {
		g_MissionConfig.pdmode = true;
		g_MissionConfig.pdmodehealth = s_difficulty == SEEDDIFF_LTK ? 0 : 255;
		g_MissionConfig.pdmodedamage = 255;
		g_MissionConfig.pdmodeaccuracy = 255;
		g_MissionConfig.pdmodereaction = 255;
		g_MissionConfig.pdmodehealthf = mpHandicapToDamageScale(g_MissionConfig.pdmodehealth);
		g_MissionConfig.pdmodedamagef = mpHandicapToDamageScale(255);
		g_MissionConfig.pdmodeaccuracyf = mpHandicapToDamageScale(255);
		g_MissionConfig.pdmodereactionf = 1.0f;
		RLOG("%s: enemy health %d%%, damage %d%%, accuracy %d%%, reaction 100%%",
				s_difficulty == SEEDDIFF_LTK ? "LTK" : "DLTK", (s32)(g_MissionConfig.pdmodehealthf * 100 + 0.5f),
				(s32)(g_MissionConfig.pdmodedamagef * 100 + 0.5f), (s32)(g_MissionConfig.pdmodeaccuracyf * 100 + 0.5f));
	} else if (g_MissionConfig.pdmode) {
		g_MissionConfig.pdmode = false;
		RLOG("Perfect Dark mode sliders are off in this seed");
	}
}

/* ------------------------------------------------------------ dropped guns */

/* "Ammo in dropped guns" (seed flags bits 15-19): 0 = the game's own amount,
 * 1-30 = that many rounds, 31 = random (1 to twice the game's amount, picked
 * once per gun). Only guns a guard let go of: the ones lying in the level and
 * the shuffled items keep the game's amounts. */
#define DROPAMMO_RANDOM 31
#define MAX_DROPPED 48

static struct { struct defaultobj *obj; s32 qty; } s_dropped[MAX_DROPPED];
static s32 s_nextdrop;

static s32 dropAmmoSetting(void)
{
	return s_seedLoaded ? (s_seedflags >> 15) & 31 : 0;
}

void randoOnGuardDrop(struct defaultobj *obj)
{
	s32 i;

	if (!randoActive() || dropAmmoSetting() == 0 || g_Vars.normmplayerisrunning) {
		return;
	}
	for (i = 0; i < MAX_DROPPED; i++) {
		if (s_dropped[i].obj == obj) {
			return;
		}
	}
	s_dropped[s_nextdrop].obj = obj;   /* oldest entry makes way */
	s_dropped[s_nextdrop].qty = -1;
	s_nextdrop = (s_nextdrop + 1) % MAX_DROPPED;
}

s32 randoDroppedGunAmmo(struct defaultobj *obj, s32 qty)
{
	s32 i, setting = dropAmmoSetting();

	if (setting == 0 || !obj) {
		return qty;
	}
	for (i = 0; i < MAX_DROPPED; i++) {
		if (s_dropped[i].obj == obj) {
			if (s_dropped[i].qty < 0) {   /* first ask: decide (asked again for the pickup text) */
				s_dropped[i].qty = setting == DROPAMMO_RANDOM ? 1 + (s32)(rngRandom() % (u32)(qty * 2)) : setting;
				RLOG("dropped gun: %d rounds (the game's amount: %d)", s_dropped[i].qty, qty);
			}
			return s_dropped[i].qty;
		}
	}
	return qty;
}

static void droppedReset(void)
{
	memset(s_dropped, 0, sizeof(s_dropped));
	s_nextdrop = 0;
}

/* The run timer as "1:02:03.4" or "2:03.4": 0 = nothing to show, 1 running,
 * 2 finished (lv.c draws it top-left when the launcher asks: PD_RANDO_TIMER=1). */
s32 randoRunTimer(char *out, s32 size)
{
	u32 ms, h, m, sec, tenth;

	if (!randoActive() || !s_seedLoaded || !(s_runflags & RUN_STARTED) || s_listPage) {
		return 0;
	}
	timerFold();
	ms = s_runms;
	h = ms / 3600000u;
	m = ms / 60000u % 60u;
	sec = ms / 1000u % 60u;
	tenth = ms / 100u % 10u;
	if (h) {
		snprintf(out, size, "%u:%02u:%02u.%u", h, m, sec, tenth);
	} else {
		snprintf(out, size, "%u:%02u.%u", m, sec, tenth);
	}
	return (s_runflags & RUN_FINISHED) ? 2 : 1;
}

/* ------------------------------------------------------------ item list
 *
 * L (N64) or I (PC) in any menu, the pause menu too: every item found so far.
 * Select goes to the next page (closes after the last), back to the previous
 * one. The menu underneath gets no input while it's open. */
#define LIST_MAX   160
#define LIST_LINE  10

static s32 s_listPages = 1;
static s32 s_listSeen;          /* frames since a menu last asked */

/* menu.c, every frame a menu is open; 1: this frame's input was the list's */
s32 randoListInput(s32 toggle, s32 next, s32 prev)
{
	if (!randoActive() || !s_seedLoaded || g_Vars.normmplayerisrunning) {
		s_listPage = 0;
		return 0;
	}
	s_listSeen = 0;
	if (s_listPage == 0) {
		s_listPage = toggle ? 1 : 0;
		return s_listPage;
	}
	if (toggle) {
		s_listPage = 0;
	} else if (next) {
		s_listPage = s_listPage < s_listPages ? s_listPage + 1 : 0;
	} else if (prev) {
		s_listPage--;
	}
	return 1;
}

/* "the Defense clearance" -> "Defense clearance" */
static const char *listName(s32 k)
{
	static const char *const articles[] = { "the ", "an ", "a " };
	const char *name = s_items[k].name;
	s32 i, j;

	for (i = 0; i < ARRAYCOUNT(articles); i++) {
		for (j = 0; articles[i][j] && name[j] == articles[i][j]; j++) {
		}
		if (!articles[i][j]) {
			return name + j;
		}
	}
	return name;
}

static s32 listCompare(const char *a, const char *b)
{
	while (*a && *b) {
		s32 x = *a >= 'a' && *a <= 'z' ? *a - 32 : *a;
		s32 y = *b >= 'a' && *b <= 'z' ? *b - 32 : *b;
		if (x != y) {
			return x - y;
		}
		a++;
		b++;
	}
	return (u8)*a - (u8)*b;
}

static Gfx *listText(Gfx *gdl, s32 x, s32 y, char *text, u32 colour)
{
	return textRender(gdl, &x, &y, text, g_CharsHandelGothicSm, g_FontHandelGothicSm, colour, 0x00000080,
			viGetWidth(), viGetHeight(), 0, 0);
}

/* `line` = name, "x3" after it when there are more, cut to fit `width` */
static void listEntry(char *line, s32 size, const char *name, s32 n, s32 width)
{
	s32 len = strlen(name), keep = len, h, w;

	do {
		s32 i;
		for (i = 0; i < keep && i < size - 10; i++) {
			line[i] = name[i];
		}
		line[i] = '\0';
		if (line[0] >= 'a' && line[0] <= 'z') {
			line[0] -= 32;
		}
		if (keep < len) {
			line[i++] = '.';
			line[i++] = '.';
			line[i] = '\0';
		}
		if (n > 1) {
			snprintf(line + i, size - i, " x%d", n);
		}
		textMeasure(&h, &w, line, g_CharsHandelGothicSm, g_FontHandelGothicSm, 0);
	} while (w > width && --keep > 4);
}

static Gfx *listRect(Gfx *gdl, s32 x1, s32 y1, s32 x2, s32 y2, u32 colour)
{
	gDPPipeSync(gdl++);
	gdl = text0f153a34(gdl, x1 * g_ScaleX, y1, x2 * g_ScaleX, y2, colour);
	gDPPipeSync(gdl++);
	return gdl;
}

/* lv.c, on top of everything */
Gfx *randoListRender(Gfx *gdl)
{
	static s16 shown[LIST_MAX];      /* an item each, by name; alike ones once */
	static u8 count[LIST_MAX];
	static char line[64];
	s32 w, h, x1, x2, y1, y2;
	s32 i, j, k, n = 0, total = 0, letters = 0, have = 0, rows, cols, per, first, top;

#ifdef PLATFORM_N64
	if (s_romflags & ROMFLAG_LIST) {
#else
	if (s_seedLoaded && getenv("PD_RANDO_LIST")) {
#endif
		s_listPage = 1 + g_Vars.lvframe60 / 300 % s_listPages;   /* test: always open, page by page */
		s_listSeen = 0;
	}
	if (s_listPage == 0) {
		return gdl;
	}
	if (++s_listSeen > 3) {          /* the menu is gone */
		s_listPage = 0;
		return gdl;
	}
	if (!g_CharsHandelGothicSm || !g_FontHandelGothicSm) {
		return gdl;
	}

#ifdef PLATFORM_N64
	g_ScaleX = g_ViRes == VIRES_HI ? 2 : 1;   /* hi-res is twice as wide, not as high */
#endif
	w = viGetWidth() / g_ScaleX;
	h = viGetHeight();
	x1 = w / 14;
	x2 = w - x1;
	y1 = h / 14;
	y2 = h - y1;

	for (k = 0; k < s_numitems; k++) {
		const char *name;

		if (s_items[k].kind == RKIND_LETTER) {
			letters++;
			have += found(k);
			continue;
		}
		if (!found(k) || s_items[k].objtype == OBJTYPE_SHIELD || s_items[k].objtype == OBJTYPE_AMMOCRATE) {
			continue;                /* body armor and ammo are used up */
		}
		total++;
		name = listName(k);
		for (i = 0; i < n && listCompare(listName(shown[i]), name) < 0; i++) {
		}
		if (i < n && listCompare(listName(shown[i]), name) == 0) {
			count[i]++;
			continue;
		}
		if (n < LIST_MAX) {
			for (j = n++; j > i; j--) {
				shown[j] = shown[j - 1];
				count[j] = count[j - 1];
			}
			shown[i] = k;
			count[i] = 1;
		}
	}

	gdl = text0f153628(gdl);
	gdl = listRect(gdl, x1, y1, x2, y2, 0x000014e0);
	gdl = listRect(gdl, x1, y1 + 15, x2, y1 + 16, 0x00a0ffa0);
	snprintf(line, sizeof(line), "Items Found: %d", total + have);
	gdl = listText(gdl, x1 + 7, y1 + 4, line, 0x8fffffff);
	top = y1 + 21;

	if (letters > 0 && s_goal == 0) {
		snprintf(line, sizeof(line), "Skedar Letters: %d/%d", have, letters);
		gdl = listText(gdl, x1 + 7, top, line, 0xffe066ff);
		for (k = 0; k < s_numitems; k++) {
			if (s_items[k].kind == RKIND_LETTER) {
				s32 x = x1 + 130 + s_items[k].arg * 14;
				char one[2];

				gdl = listRect(gdl, x, top + 9, x + 10, top + 10, found(k) ? 0xffe066ff : 0x707070ff);
				if (found(k)) {
					for (j = 0; s_items[k].name[j + 1]; j++) {
					}
					one[0] = s_items[k].name[j];
					one[1] = '\0';
					gdl = listText(gdl, x + 2, top, one, 0xffe066ff);
				}
			}
		}
		top += 15;
	}

	rows = (y2 - top - LIST_LINE - 6) / LIST_LINE;
	if (rows < 1) {
		rows = 1;
	}
	cols = n > rows ? 2 : 1;
	per = rows * cols;
	s_listPages = n > 0 ? (n + per - 1) / per : 1;
	if (s_listPage > s_listPages) {
		s_listPage = s_listPages;
	}
	first = (s_listPage - 1) * per;

	if (n == 0) {
		gdl = listText(gdl, x1 + 7, top, "Nothing yet.", 0xc0c0c0ff);
	}
	for (i = 0; i < per && first + i < n; i++) {
		listEntry(line, sizeof(line), listName(shown[first + i]), count[first + i], (x2 - x1 - 7) / cols - 5);
		gdl = listText(gdl, x1 + 7 + (i / rows) * ((x2 - x1 - 7) / cols), top + (i % rows) * LIST_LINE, line, 0xf0f0f0ff);
	}

	if (s_listPages > 1) {
		snprintf(line, sizeof(line), "Page %d/%d", s_listPage, s_listPages);
		gdl = listText(gdl, x2 - 52, y1 + 4, line, 0xa0a0a0ff);
	}
#ifdef PLATFORM_N64
	gdl = listText(gdl, x1 + 7, y2 - LIST_LINE - 2, s_listPages > 1 ? "A: Next Page   B: Previous Page   L: Close" : "L: Close", 0xa0a0a0ff);
#else
	gdl = listText(gdl, x1 + 7, y2 - LIST_LINE - 2, s_listPages > 1 ? "Enter: Next Page   Esc: Previous Page   I: Close" : "I: Close", 0xa0a0a0ff);
#endif
#ifdef PLATFORM_N64
	g_ScaleX = 1;
#endif
	return text0f153780(gdl);
}

/* ------------------------------------------------------------ level unlocks */

static s32 soloIndexOfStage(s32 stagenum)
{
	s32 i;
	for (i = 0; i <= SOLOSTAGEINDEX_DUEL; i++) {
		if (g_SoloStages[i].stagenum == stagenum) {
			return i;
		}
	}
	return -1;
}

/* A level opens when it's a start level, its clearance is found, the level
 * before it in the chain is beaten, or (special missions) its parent is beaten. */
static s32 stageOpenNow(s32 stageindex)
{
	s32 stagenum = g_SoloStages[stageindex].stagenum;
	s32 i, k;

	for (i = 0; i < 3; i++) {
		if (s_start[i] == stagenum) {
			return 1;
		}
	}

	for (k = 0; k < s_numitems; k++) {
		if (s_items[k].kind == RKIND_CLEARANCE && s_items[k].arg == stagenum && found(k)) {
			return 1;
		}
	}

	if (stageindex > 0 && stageindex <= SOLOSTAGEINDEX_SKEDARRUINS && (s_beaten & (1u << (stageindex - 1)))) {
		return 1;
	}

	for (i = 0; i < s_numbonus; i++) {
		if (s_bonus[i][0] == stagenum) {
			s32 parent = soloIndexOfStage(s_bonus[i][1]);
			if (parent >= 0 && (s_beaten & (1u << parent))) {
				return 1;
			}
		}
	}

	return 0;
}

/* The open levels, one bit per solo index. The mission list asks about every
 * level many times a frame and each answer goes through all of the seed's
 * items, which made the list crawl on the N64: they're only worked out again
 * when an item was found or a level beaten. */
static u32 openStages(void)
{
	static u32 open, beaten, items[8];
	static s32 valid;
	s32 i, words = (s_numitems + 31) / 32, same = valid && beaten == s_beaten && words <= ARRAYCOUNT(items);

	for (i = 0; same && i < words; i++) {
		same = items[i] == s_found[i];
	}
	if (!same) {
		open = 0;
		for (i = 0; i <= SOLOSTAGEINDEX_DUEL; i++) {
			if (stageOpenNow(i)) {
				open |= 1u << i;
			}
		}
		for (i = 0; i < words && i < ARRAYCOUNT(items); i++) {
			items[i] = s_found[i];
		}
		beaten = s_beaten;
		valid = 1;
	}
	return open;
}

static s32 stageOpen(s32 stageindex)
{
	return (openStages() >> stageindex) & 1;
}

/* isStageDifficultyUnlocked: -1 = not a rando game (use the game's rule). */
static s32 stageUnlocked(s32 stageindex, s32 difficulty)
{
	if (!randoActive() || !s_seedLoaded || g_MissionConfig.iscoop || g_MissionConfig.isanti) {
		return -1;
	}
	if (stageindex < 0 || stageindex > SOLOSTAGEINDEX_DUEL) {
		return 0;
	}
#ifndef PLATFORM_N64
	if (getenv("PD_RANDO_ALLOPEN")) {   /* test launches only: every mission on every difficulty */
		return 1;
	}
#endif
	return difficulty == seedMenuDifficulty() && stageOpen(stageindex);
}

s32 randoStageUnlocked(s32 stageindex, s32 difficulty)
{
	s32 r = stageUnlocked(stageindex, difficulty);
#ifndef PLATFORM_N64
	{
		/* each new question once: the menu asks every frame */
		static u8 seen[32 * 4 * 3];
		u32 key = ((u32)stageindex & 31) * 12 + ((u32)difficulty & 3) * 3 + (u32)(r + 1);
		if (key < sizeof(seen) && !seen[key]) {
			seen[key] = 1;
			RLOG("menu asks: mission %d difficulty %d -> %d (coop %d anti %d seed diff %d)", stageindex, difficulty, r,
					g_MissionConfig.iscoop, g_MissionConfig.isanti, s_difficulty);
		}
	}
#endif
	return r;
}

/* Objectives that fail as the level loads (an objective item not found yet,
 * so it isn't in the level) fail quietly: no "Objective N: Failed" as you
 * start, as in the GoldenEye randomizer. Later failures are announced.
 * (s_objchecks: objective checks since the level loaded) */

void randoObjectivesChecked(void)
{
	s_objchecks++;
}

s32 randoObjectiveFailQuiet(void)
{
	if (randoActive() && s_seedLoaded && !g_Vars.normmplayerisrunning && s_objchecks < 60) {
		RLOG("an objective failed as the level loaded (not announced)");
		return 1;
	}
	return 0;
}

s32 randoMissionListAll(void)
{
	return randoActive() && s_seedLoaded && !g_MissionConfig.iscoop && !g_MissionConfig.isanti;
}

/* The mission list shows only what you can play now (as in the GoldenEye
 * randomizer, where a locked level isn't on the list at all): the open
 * missions in order, then the open special missions. */
static u32 listOpen(void)
{
#ifndef PLATFORM_N64
	if (getenv("PD_RANDO_ALLOPEN")) {
		return 0xffffffff;
	}
#endif
	return randoMissionListAll() ? openStages() : 0;
}

static s32 listCount(s32 first, s32 last)
{
	u32 open = listOpen();
	s32 i, n = 0;
	for (i = first; i <= last; i++) {
		n += (open >> i) & 1;
	}
	return n;
}

/* the pos-th open level from first to last, or `first` */
static s32 listStage(s32 first, s32 last, s32 pos)
{
	u32 open = listOpen();
	s32 i;
	for (i = first; i <= last; i++) {
		if (((open >> i) & 1) && pos-- == 0) {
			return i;
		}
	}
	return first;
}

s32 randoListMainCount(void)
{
	return listCount(0, SOLOSTAGEINDEX_SKEDARRUINS);
}

s32 randoListMainStage(s32 pos)
{
	return listStage(0, SOLOSTAGEINDEX_SKEDARRUINS, pos);
}

s32 randoListSpecialCount(void)
{
	return listCount(SOLOSTAGEINDEX_SKEDARRUINS + 1, SOLOSTAGEINDEX_DUEL);
}

s32 randoListSpecialStage(s32 pos)
{
	return listStage(SOLOSTAGEINDEX_SKEDARRUINS + 1, SOLOSTAGEINDEX_DUEL, pos);
}

/* list position of a main mission, or -1 when it isn't listed */
s32 randoListPosOfStage(s32 stageindex)
{
	u32 open = listOpen();
	s32 pos = 0;
	if (stageindex < 0 || stageindex > SOLOSTAGEINDEX_SKEDARRUINS || !((open >> stageindex) & 1)) {
		return -1;
	}
	for (open &= (1u << stageindex) - 1; open; open &= open - 1) {
		pos++;
	}
	return pos;
}

#ifndef PLATFORM_N64
/* test: PD_RANDO_UNLOCKDUMP=1 logs which missions are open */
static void unlockDump(void)
{
	s32 i;
	char line[160];
	s32 n = 0;

	for (i = 0; i <= SOLOSTAGEINDEX_DUEL; i++) {
		if (randoStageUnlocked(i, seedMenuDifficulty()) == 1) {
			n += snprintf(line + n, sizeof(line) - n, " %d", i);
		}
	}
	RLOG("open missions (solo index):%s", n ? line : " none");
}
#endif

void randoStageCompleted(s32 stageindex, s32 secs)
{
	s32 i, nbeaten = 0;

	if (!randoMissionListAll() || stageindex < 0 || stageindex > SOLOSTAGEINDEX_DUEL) {
		return;
	}
	s_beaten |= 1u << stageindex;
	if (s_carry.best[stageindex] == 0 || secs < s_carry.best[stageindex]) {
		s_carry.best[stageindex] = secs;
	}
	if (stageindex == s_visit && s_playerReady) {
		s_visitsecs = playerGetMissionTime() / 60;
		snapshot();
		s_completed = 1;
		commit(1);
	}
	for (i = 0; i < CARRY_STAGES; i++) {
		nbeaten += (s_beaten >> i) & 1;
	}
	runLog("*** MISSION COMPLETE: %s (%d levels beaten) [run %d s]", s_stagenames[stageindex], nbeaten, runSeconds());
	if (g_SoloStages[stageindex].stagenum == STAGE_SKEDARRUINS && (s_runflags & RUN_STARTED)
			&& !(s_runflags & RUN_FINISHED)) {
		timerFold();
		s_runflags |= RUN_FINISHED;   /* the seed is done: the timer stops (and turns green) */
		s_timerLive = 0;
		runLog("*** SKEDAR RUINS BEATEN: seed finished [run %d s]", (s32)(s_runms / 1000));
	}
	saveWrite();
}
