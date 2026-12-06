/*
 * Perfect Dark randomizer runtime. See include/game/rando.h for the hooks.
 *
 * The PC port reads each level's setup from the ROM and converts it to native
 * structs when the level loads (port/src/preprocess/filesetup.c), so every
 * change happens here, on the loaded data (the setup sources only feed N64 builds).
 *
 * Rando mode is on when $S/rando/seed.bin exists (written by the launcher /
 * randomizer.generate). PD_RANDO=1 forces it for tests.
 */

#include <ultra64.h>
#include <string.h>
#include <stdlib.h>
#include "constants.h"
#include "bss.h"
#include "data.h"
#include "types.h"
#include "game/rando.h"
#include "game/setuputils.h"
#include "game/inv.h"
#include "game/bondgun.h"
#include "game/game_0b0fd0.h"
#include "game/hudmsg.h"
#include "game/prop.h"
#include "game/propobj.h"
#include "lib/main.h"
#include "lib/memp.h"
#include "lib/rng.h"
#include "game/chr.h"
#include "game/chrai.h"
#include "game/stagetable.h"
#include "game/pad.h"
#include "game/mplayer/mplayer.h"
#include "game/player.h"
#include "game/playerreset.h"
#include "game/stagetable.h"
#include "lib/vi.h"
#include <stdio.h>
#include <stdarg.h>
#include <time.h>

#ifndef PLATFORM_N64
#include "fs.h"
#include "system.h"
#define RLOG(...) sysLogPrintf(LOG_NOTE, "rando: " __VA_ARGS__)
#else
#define RLOG(...)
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

static void droppedReset(void);
/* seed difficulty byte: 0-2 Agent/SA/PA, 3 LTK, 4 DLTK (Perfect Dark mode on PA objects) */
#define SEEDDIFF_LTK  3
#define SEEDDIFF_DLTK 4
/* Settings in the seed flags (generate.Settings.flags), as in the GoldenEye randomizer. */
#define SETTING_SHOW_HANDOVER 0x0010    /* announce this level's own items handed over at the start */
#define SETTING_NO_GLOW       0x0200    /* keys and gadgets don't glow */
#define SETTING_CARRIER_SAME  0x0400    /* guards carrying an item look like the rest */

static s32 s_numplaced;         /* items in this level */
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
#else
#define timerFold()
#define timerStart()
#endif

static const char *savePath(void)
{
	static char path[96];
	snprintf(path, sizeof(path), "$S/rando/save-%08x%08x-%x.bin", s_seedhi, s_seedlo, s_seedflags);
	return path;
}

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
#ifndef PLATFORM_N64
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
#endif
}

static void saveWrite(void)
{
#ifndef PLATFORM_N64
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
#endif
}

#ifndef PLATFORM_N64
/* closing the game: the level is left, and the time counted since the last save write is kept */
static void saveAtExit(void)
{
	if (s_visit >= 0) {
		visitLeave();
	} else if (s_timerLive) {
		saveWrite();
	}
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
#else
#define runLog(...)
#endif

static s32 runSeconds(void)
{
	timerFold();
	return (s32)(s_runms / 1000);
}

static void seedLoad(void)
{
#ifndef PLATFORM_N64
	u32 size = 0;
	u8 *buf = fsFileLoad("$S/rando/seed.bin", &size);
	s32 i;

	if (!buf) {
		return;
	}

	if (size < SEED_HEADER || memcmp(buf, "PDRS", 4) != 0 || rd16(buf + 4) != SEED_VERSION) {
		RLOG("seed.bin is not a version %d seed - ignored", SEED_VERSION);
		free(buf);
		return;
	}

	s_difficulty = buf[6];
	s_goal = buf[7];
	s_seedflags = rd32(buf + 8);
	s_seedlo = rd32(buf + 12);
	s_seedhi = rd32(buf + 16);
	memcpy(s_start, buf + 20, 3);
	s_numbonus = buf[23] > 4 ? 4 : buf[23];
	for (i = 0; i < s_numbonus; i++) {
		s_bonus[i][0] = buf[24 + i * 2];
		s_bonus[i][1] = buf[25 + i * 2];
	}
	s_numitems = rd16(buf + 32);
	s_numplaces = rd16(buf + 34);

	if (size < SEED_HEADER + (u32)s_numitems * SEED_ITEM_BYTES + (u32)s_numplaces * SEED_PLACE_BYTES) {
		RLOG("seed.bin is cut short - ignored");
		free(buf);
		return;
	}

	s_items = calloc(s_numitems ? s_numitems : 1, sizeof(*s_items));
	s_places = calloc(s_numplaces ? s_numplaces : 1, sizeof(*s_places));

	for (i = 0; i < s_numitems; i++) {
		const u8 *p = buf + SEED_HEADER + i * SEED_ITEM_BYTES;
		struct randoitem *it = &s_items[i];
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
		const u8 *p = buf + SEED_HEADER + s_numitems * SEED_ITEM_BYTES + i * SEED_PLACE_BYTES;
		s_places[i].stage = p[0];
		s_places[i].spottype = p[1];
		s_places[i].spot = rd16(p + 2);
		s_places[i].item = rd16(p + 4);
	}

	{
		u32 tail = SEED_HEADER + s_numitems * SEED_ITEM_BYTES + s_numplaces * SEED_PLACE_BYTES;
		if (size > tail) {
			s_numloadout = buf[tail] > 4 ? 4 : buf[tail];
			if (size >= tail + 1 + s_numloadout) {
				memcpy(s_loadout, buf + tail + 1, s_numloadout);
			} else {
				s_numloadout = 0;
			}
			tail += 1 + s_numloadout;
			if (size >= tail + 4) {
				s_mirrormask = rd32(buf + tail);   /* mirror mode: one bit per solo stage index */
				tail += 4;
			}
			if (size >= tail + 1) {
				s32 n = buf[tail];
				for (i = 0; i < n && i < MAX_LOCKS && size >= tail + 1 + (i + 1) * 6; i++) {
					const u8 *q = buf + tail + 1 + i * 6;
					s_locks[i].stage = q[0];
					s_locks[i].bit = q[1];
					s_locks[i].door = rd16(q + 2);
					s_locks[i].item = rd16(q + 4);
				}
				s_numlocks = i;
			}
		}
	}

	free(buf);
	s_found = calloc((s_numitems + 31) / 32 + 1, sizeof(u32));
	s_seedLoaded = 1;
	saveLoad();
	if ((s_runflags & RUN_STARTED) && !(s_runflags & RUN_FINISHED)) {
		timerStart();   /* a run in progress: the game being open counts */
	}
	atexit(saveAtExit);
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
#endif
}

s32 randoActive(void)
{
	if (!s_checked) {
		s_checked = 1;
#ifndef PLATFORM_N64
		const char *force = getenv("PD_RANDO");
		seedLoad();
		s_active = s_seedLoaded || (force && force[0] == '1');
#endif
		RLOG("%s", s_active ? "on" : "off");
	}
	return s_active;
}

/* The goal: every Skedar letter found (letters goal) or every other level
 * beaten (all goal). Seeds and saves come next; PD_RANDO_GOAL=1 forces it. */
static s32 found(s32 i);
static void unlockDump(void);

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

/* Running out of Devastator grenades never fails Skedar Ruins: its
 * check (ailist 0x1024) is renumbered below 0x1000, so the level never starts
 * it as a background script (game_00b820.c starts every id >= 0x1000). */
static void skedarNoGrenadeFail(void)
{
	s32 i;

	if (!g_StageSetup.ailists) {
		return;
	}

	for (i = 0; g_StageSetup.ailists[i].list != NULL; i++) {
		if (g_StageSetup.ailists[i].id == 0x1024) {
			g_StageSetup.ailists[i].id = 0x0ffe;
			RLOG("Skedar Ruins: grenade-wasted check off");
			return;
		}
	}

	RLOG("Skedar Ruins: grenade-wasted check not found");
}

/* ------------------------------------------------------------ item placement */

#define POSFLAGS  (OBJFLAG_ASSIGNEDTOCHR | OBJFLAG_INSIDEANOTHEROBJ)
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
	obj->flags2 = (obj->flags2 & ~EXCLFLAGS) | (spot->flags2 & EXCLFLAGS);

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
 * The original item keeps its tag wherever it went, so objectives that check
 * "has the player got it" still find it.
 */
#define AICMD_GIVEOBJTOCHR   0x006a
#define AICMD_SETOBJFLAG     0x00aa
#define AICMD_UNSETOBJFLAG   0x00ab
#define AICMD_SETOBJFLAG2    0x00ad
#define AICMD_UNSETOBJFLAG2  0x00ae
#define AICMD_DISABLEOBJ     0x0117
#define MAX_SCRIPT_SPOTS     16

struct scriptspot {
	s32 spot;     /* props index */
	s32 tmpl;     /* a tag command to copy */
	u8 oldtag, newtag;
};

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

static void noteGives(u8 *cmd, s32 type, void *ctx)
{
	if (type == AICMD_GIVEOBJTOCHR) {
		((u8 *)ctx)[cmd[2]] = 1;
	}
}

struct retagctx {
	struct scriptspot *s;
	s32 n;
	s32 rescue;       /* Rescue's lab coats: the random disables are switched off */
	u8 deadtag;
	s32 patched;
};

static void retagCommand(u8 *cmd, s32 type, void *vctx)
{
	struct retagctx *ctx = vctx;
	s32 k;

	if (type == AICMD_GIVEOBJTOCHR || type == AICMD_SETOBJFLAG || type == AICMD_UNSETOBJFLAG
			|| type == AICMD_SETOBJFLAG2 || type == AICMD_UNSETOBJFLAG2) {
		for (k = 0; k < ctx->n; k++) {
			if (cmd[2] == ctx->s[k].oldtag) {
				cmd[2] = ctx->s[k].newtag;
				ctx->patched++;
				break;
			}
		}
	}
	if (ctx->rescue && type == AICMD_DISABLEOBJ && (cmd[2] == 0x00 || (cmd[2] >= 0x3e && cmd[2] <= 0x41))) {
		cmd[2] = ctx->deadtag;   /* "keep 1 lab coat of 5 at random": off, the shuffle placed what's here */
		ctx->patched++;
	}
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
	s32 nscript = 0, rescueCoats = 0, s;
	u8 deadTag = 0xff;

	if (!s_seedLoaded || !p) {
		return;
	}

	while (((struct defaultobj *)p)->type != OBJTYPE_END) {
		p += setupGetCmdLength(p);
		n++;
	}

	orig = malloc((n + 1) * sizeof(*orig));
	placeOf = malloc(n * sizeof(s16));
	homeAt = malloc(n * sizeof(s16));
	killLink = calloc(n, 1);
	homeNew = malloc(s_numitems * sizeof(s16));
	appendedAt = malloc(s_numitems * sizeof(s16));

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

	if (!s_placeIdx) {
		s_placeIdx = malloc((s_numplaces + 1) * sizeof(s16));
	}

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

		tagOf = malloc(n * sizeof(s16));
		tagCmd = malloc(n * sizeof(s16));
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
		for (i = 0; i < n && nscript < MAX_SCRIPT_SPOTS; i++) {
			if (placeOf[i] < 0 || placeOf[i] == homeAt[i] || tagOf[i] < 0 || tagOf[i] > 255 || !gives[tagOf[i]]) {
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
			nscript++;
		}
		/* Rescue: lab coat 1's place shuffled -> the other four go, the random disables are off */
		if (stageGetIndex(stagenum) == STAGEINDEX_RESCUE) {
			for (i = 0; i < n; i++) {
				if (tagOf[i] == 0x00 && placeOf[i] >= 0 && placeOf[i] != homeAt[i]) {
					rescueCoats = 1;
				}
			}
			while (nt > 0 && used[nt]) {
				nt--;
			}
			deadTag = (u8)(nt > 0 ? nt : 0xff);
		}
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

	if (nscript > 0 || rescueCoats) {
		struct retagctx ctx;

		ctx.s = scr;
		ctx.n = nscript;
		ctx.rescue = rescueCoats;
		ctx.deadtag = deadTag;
		ctx.patched = 0;
		forEachAiCommand(retagCommand, &ctx);
		for (s = 0; s < nscript; s++) {
			RLOG("script spot %d: tag 0x%02x -> 0x%02x (a shuffled item is handed over)", scr[s].spot, scr[s].oldtag, scr[s].newtag);
		}
		RLOG("script commands retargeted: %d%s", ctx.patched, rescueCoats ? " (Rescue lab coats: 1 shuffled, 4 removed)" : "");
	}

	free(orig);
	free(placeOf);
	free(homeAt);
	free(killLink);
	free(homeNew);
	free(appendedAt);
	free(tagOf);
	free(tagCmd);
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

/* test/data: PD_RANDO_SPOTDUMP=1 writes $S/propdump/spots-<stage>.txt once the
 * level's objects exist, then quits. Raw material for Anywhere-mode hiding
 * spots (randomizer/survey/spots.py):
 *   S x y z room                      where the player starts
 *   P pad x y z room lift flags       every pad
 *   W wp pad n1 n2 ...                guard route network (neighbour = waypoint index | flag bits)
 *   D idx pad keyflags flags flags2 doorflags doortype r1 r2 ...   doors (rooms they touch)
 *   O idx type model pad flags flags2 flags3 maxdamage live r1 ... every other object
 *   C idx chrnum pad body head spawnflags flags flags2 team live armed r1 ...  characters */
static void spotDump(s32 stagenum)
{
	char path[64];
	u32 *p = g_StageSetup.props;
	s32 i, j;
	FILE *f;
	struct pad pad;

	snprintf(path, sizeof(path), "$S/propdump/spots-%02x.txt", stagenum);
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
		padUnpack(i, PADFIELD_POS | PADFIELD_ROOM | PADFIELD_LIFT | PADFIELD_FLAGS, &pad);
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
#endif
	if (getenv("PD_RANDO_UNLOCKDUMP")) {
		unlockDump();
	}
	if (s_visit >= 0) {
		visitLeave();
	}
	s_numgive = 0;
	s_objchecks = 0;
	droppedReset();
	s_numtrack = 0;
	s_kingLocked = 0;
	s_kingdoor[0] = s_kingdoor[1] = NULL;

	if (!randoActive() || g_Vars.normmplayerisrunning) {
		return;
	}

	if (stagenum == STAGE_SKEDARRUINS) {
		skedarNoGrenadeFail();
	}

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
			/* "Announce carried items when a level starts" */
			struct prop *prop = obj->prop;   /* the pickup of a used-up object clears obj->prop */
			s32 op = propPickupByPlayer(prop, (s_seedflags & SETTING_SHOW_HANDOVER) != 0);
			propExecuteTickOperation(prop, op);
		}
	}

	for (i = 0; i < ARRAYCOUNT(ammo); i++) {
		g_Vars.currentplayer->ammoheldarr[i] = ammo[i];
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

/* These two levels set your health themselves (a hit kills you in The Duel,
 * Maian SOS starts at half): what you carry is left alone there. */
static s32 ownHealth(s32 soloindex)
{
	return g_SoloStages[soloindex].stagenum == STAGE_DUEL || g_SoloStages[soloindex].stagenum == STAGE_MAIANSOS;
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

/* What a level's objectives use up comes back when you enter it, however many
 * you spent elsewhere: otherwise a wasted mine would end the run. */
static void topUp(void)
{
	s32 stagenum = g_Vars.stagenum;
	s32 i, k;

	for (k = 0; k < s_numitems; k++) {   /* gadgets: ECM mines, target amplifiers... */
		const struct randoitem *it = &s_items[k];
		if (found(k) && it->kind == RKIND_ITEM && it->objtype == OBJTYPE_WEAPON && it->weaponnum >= CARRY_GUNS
				&& it->weaponnum != WEAPON_CLOAKINGDEVICE) {
			starterAmmo(it->weaponnum);
		}
	}
	if (stagenum == STAGE_CHICAGO && invHasSingleWeaponExcAllGuns(WEAPON_REMOTEMINE)) {
		ammoAtLeast(AMMOTYPE_REMOTE_MINE, 1);
	}
	if (stagenum == STAGE_AIRFORCEONE && invHasSingleWeaponExcAllGuns(WEAPON_TIMEDMINE)) {
		ammoAtLeast(AMMOTYPE_TIMED_MINE, 1);
	}
	if (stagenum == STAGE_DEEPSEA && invHasSingleWeaponExcAllGuns(WEAPON_FARSIGHT)) {
		ammoAtLeast(AMMOTYPE_FARSIGHT, 8);
	}
	if (stagenum == STAGE_EXTRACTION) {   /* the office wall */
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
		if (found(k) && s_items[k].kind == RKIND_ITEM && s_items[k].objtype == OBJTYPE_WEAPON) {
			modelmgrLoadProjectileModeldefs(s_items[k].weaponnum);
			invGiveSingleWeapon(s_items[k].weaponnum);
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
	static s32 frames;
	struct carry before;

	if (s_visit < 0 || !s_playerReady || g_Vars.lvupdate240 <= 0 || !g_Vars.currentplayer
			|| !g_Vars.currentplayer->prop || !g_Vars.currentplayer->prop->chr) {
		return;
	}
	if (g_Vars.currentplayer->isdead && !s_died && !s_completed) {
		s_died = 1;
		runLog("    DIED on %s", s_stagenames[s_visit]);
	}
	findAmmoTick();
	if (s_completed || s_givePending || ++frames % 15 != 0) {
		return;
	}
	s_visitsecs = playerGetMissionTime() / 60;
	snapshot();
	before = s_carry;
	commit(0);
	if (memcmp(&before, &s_carry, sizeof(before)) != 0) {
		saveWrite();
	}
}

s32 randoJpAutoAim(void)
{
	return s_seedLoaded && (s_seedflags & SETTING_JP_AUTOAIM) && !g_Vars.normmplayerisrunning;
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
			if (!wasfound) {
				findAmmoStart();
				saveWrite();
				runLog("    FOUND item #%d on %s: %s [run %d s]", k, s_visit >= 0 ? s_stagenames[s_visit] : "?",
						s_items[k].name, runSeconds());
			} else if (s_items[k].objtype == OBJTYPE_SHIELD) {
				runLog("    picked up #%d on %s again (respawned armor)", k, s_visit >= 0 ? s_stagenames[s_visit] : "?");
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

void randoTick(void)
{
#ifndef PLATFORM_N64
	{
		/* data: PD_RANDO_SPOTDUMP=1 dumps the level a few frames into play (everything exists by then) */
		const char *dump = getenv("PD_RANDO_SPOTDUMP");
		if (dump && dump[0] == '1' && g_Vars.lvframenum > 3 && g_Vars.currentplayer && g_Vars.currentplayer->prop
				&& g_Vars.stagenum < STAGE_TITLE) {
			spotDump(g_Vars.stagenum);
		}
	}
#endif
	if (s_givePending && g_Vars.lvupdate240 > 0 && g_Vars.currentplayer && !g_Vars.normmplayerisrunning) {
		giveOwnItems();
	}
	carryTick();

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
		/* test: PD_RANDO_TESTPICKUP=n collects tracked pickup n ~2 s into play */
		static s32 frames;
		const char *t = getenv("PD_RANDO_TESTPICKUP");
		if (t && s_numtrack > 0 && g_Vars.lvupdate240 > 0 && ++frames == 120) {
			s32 n = atoi(t) % s_numtrack;
			if (s_trackObj[n] && s_trackObj[n]->prop) {
				struct prop *prop = s_trackObj[n]->prop;   /* a crate clears obj->prop when collected */
				s32 op = propPickupByPlayer(prop, true);
				propExecuteTickOperation(prop, op);
				RLOG("test pickup %d done (op %d)", n, op);
			}
		}
		if (t && frames == 360) {   /* the game kept running 4 s after the pickup: quit so the log is flushed */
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
		saveWrite();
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

	s_mirrorNow = s_seedLoaded && !g_Vars.normmplayerisrunning && k >= 0 && ((s_mirrormask >> k) & 1);
#ifndef PLATFORM_N64
	{
		const char *force = getenv("PD_RANDO_MIRROR");   /* test: 1 forces it on, 0 off */
		if (force && !g_Vars.normmplayerisrunning && k >= 0) {
			s_mirrorNow = force[0] == '1';
		}
	}
#endif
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
	if (randoMirrorOn()) {
		gdl->words.w0 = (u32)G_MIRROR_EXT << 24;
		gdl->words.w1 = on;
		gdl++;
	}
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

	if (!randoActive() || !s_seedLoaded || !(s_runflags & RUN_STARTED)) {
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
static s32 stageOpen(s32 stageindex)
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
static s32 listOpen(s32 stageindex)
{
	return stageUnlocked(stageindex, seedMenuDifficulty()) == 1;
}

s32 randoListMainCount(void)
{
	s32 i, n = 0;
	for (i = 0; i <= SOLOSTAGEINDEX_SKEDARRUINS; i++) {
		n += listOpen(i);
	}
	return n;
}

s32 randoListMainStage(s32 pos)
{
	s32 i;
	for (i = 0; i <= SOLOSTAGEINDEX_SKEDARRUINS; i++) {
		if (listOpen(i) && pos-- == 0) {
			return i;
		}
	}
	return 0;
}

s32 randoListSpecialCount(void)
{
	s32 i, n = 0;
	for (i = SOLOSTAGEINDEX_SKEDARRUINS + 1; i <= SOLOSTAGEINDEX_DUEL; i++) {
		n += listOpen(i);
	}
	return n;
}

s32 randoListSpecialStage(s32 pos)
{
	s32 i;
	for (i = SOLOSTAGEINDEX_SKEDARRUINS + 1; i <= SOLOSTAGEINDEX_DUEL; i++) {
		if (listOpen(i) && pos-- == 0) {
			return i;
		}
	}
	return SOLOSTAGEINDEX_SKEDARRUINS + 1;
}

/* list position of a main mission, or -1 when it isn't listed */
s32 randoListPosOfStage(s32 stageindex)
{
	s32 i, pos = 0;
	for (i = 0; i <= SOLOSTAGEINDEX_SKEDARRUINS; i++) {
		if (listOpen(i)) {
			if (i == stageindex) {
				return pos;
			}
			pos++;
		}
	}
	return -1;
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
#ifndef PLATFORM_N64
		s_timerLive = 0;
#endif
		runLog("*** SKEDAR RUINS BEATEN: seed finished [run %d s]", (s32)(s_runms / 1000));
	}
	saveWrite();
}
