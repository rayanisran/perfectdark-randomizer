#ifndef IN_GAME_RANDO_H
#define IN_GAME_RANDO_H
#include <ultra64.h>

/*
 * Perfect Dark randomizer runtime (src/game/rando.c).
 *
 * Hooks:
 *   lv.c   lvReset: randoPatchSetup() right after setupLoadFiles(), before the
 *          level's objects are created; randoStageStarted() after setupCreateProps().
 *   lv.c   lvTick: randoTick() once per frame.
 */

s32 randoActive(void);
void randoPatchSetup(s32 stagenum);
void randoStageStarted(s32 stagenum);
void randoTick(void);
s32 randoSkipIntroLoadout(void);
s32 randoGiveLoadout(s32 *right, s32 *left);
void randoPlayerReady(void);
s32 randoHasEyespy(void);
s32 randoInventorySlots(void);
s32 randoJpAutoAim(void);
s32 randoBestTime(s32 stageindex, s32 difficulty);
struct defaultobj;
s32 randoOnPickup(struct defaultobj *obj, s32 showhudmsg);
void randoGivesNothing(s32 tagnum);
s32 randoWants(struct defaultobj *obj);
s32 randoNotThrown(struct defaultobj *obj);
s32 randoScriptAmmo(s32 ammotype, s32 have);
f32 randoFarsightDist(void);
s32 randoStageUnlocked(s32 stageindex, s32 difficulty);
s32 randoMissionListAll(void);
void randoObjectivesChecked(void);
s32 randoObjectiveFailQuiet(void);
s32 randoListMainCount(void);
s32 randoListMainStage(s32 pos);
s32 randoListSpecialCount(void);
s32 randoListSpecialStage(s32 pos);
s32 randoListPosOfStage(s32 stageindex);
void randoStageCompleted(s32 stageindex, s32 secs);
s32 randoRunTimer(char *out, s32 size);
void randoOnGuardDrop(struct defaultobj *obj);
s32 randoDroppedGunAmmo(struct defaultobj *obj, s32 qty);
s32 randoMirrorOn(void);
s32 randoMirrorInputOn(void);
Gfx *randoMirrorBegin(Gfx *gdl);
Gfx *randoMirrorEnd(Gfx *gdl);
f32 randoMirrorX(f32 x);
struct prop;
u32 randoGlow(struct prop *prop);
Gfx *randoGlowBegin(Gfx *gdl, u32 tint);
Gfx *randoGlowEnd(Gfx *gdl, u32 tint);
s32 randoListInput(s32 toggle, s32 next, s32 prev);
Gfx *randoListRender(Gfx *gdl);
#ifdef PLATFORM_N64
void randoBootStage(s32 *stagenum);
s32 randoTimerWanted(void);
struct gamefile;
void randoDefaultSettings(struct gamefile *file);
#endif

#endif
