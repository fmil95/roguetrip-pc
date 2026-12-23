/*
 * rt_tween.h: 60 pictures a second (fps_limit=60).
 *
 * The game goes on in steps, 20 a second, and draws the picture of each. With
 * this, the pictures in between are drawn too, with the camera and the models
 * part of the way from where they were one step before. The game itself is the
 * same: only what is drawn changes (port/src/game/tween.cpp).
 */
#ifndef RT_TWEEN_H
#define RT_TWEEN_H

#include "main.h"
#include "main_b.h"
#include "engine_math.h"
#include "model_walk.h"

#ifdef __cplusplus
extern "C" {
#endif

extern s32 rt_tween_on; /* the running game draws pictures in between */
extern s32 rt_tween;    /* one of them is being made now: nothing of the game's may change */

/* A model's position has a fraction besides its whole units: what is being walked now, at `w->pos` */
extern float rt_tween_part[3];

/* before the models of a step are walked, and when the level ends */
void rtTweenStep(void);
void rtTweenStop(void);
/* draws the models where they are, with the fractions of their places: the vehicle being chosen */
void rtTweenPreview(RenderFrame *f);
/* what of the step's picture is the HUD's */
void rtTweenHud(RenderFrame *f, s32 end);
/* `size` bytes of its primitives, from `prims`, are a name or an arrow over a place in the level, that was
 * drawn for `scr` on the screen: they are to stay over it. One `label` for each thing */
#define LABEL_PHOTO         0
#define LABEL_TOURIST       1
#define LABEL_TOURIST_ARROW 2
#define LABELS              3
void rtTweenLabel(s32 label, s32 view, Vec3 *pos, Vec3 *scr, void *prims, s32 size);
/* whether its models are left for rtTweenShow */
s32 rtTweenModels(RenderFrame *f);
/* shows the pictures between the last step's and this one's, which is `f`, and finishes this one */
void rtTweenShow(RenderFrame *f, s32 start, s32 rate);

/* the textures that move by themselves went on by `frames`, but not more than `most` rows */
void rtTweenScrolls(Scroll *list, s32 count, s32 frames, s32 most);
/* the colors of a grid's cells, that change a little in each step. One `list` for each kind of them; put:
 * the grid is somewhere else than in the last step, and these are not to be mixed with those of it */
#define COLOR_LISTS 2
void rtTweenColors(s32 list, u32 **cells, s32 count, s32 put);
/* what has its place at `pos`, a node's, was put there in this step and did not move */
void rtTweenPut(Vec3 *pos);

/* the third of an object's sizes (Car.unkA) in this step, that has it in whole 128ths */
void rtTweenHeight(Car *car, float size);
/* an object's sizes for the picture being made, 4096: its own. Returns whether they are not */
s32 rtTweenSizes(Car *car, s32 *size);

/* the walk (model_walk.cpp): each puts the position in `pos` and rt_tween_part, and the turn in `m` */
void rtTweenCamera(Vec3 *pos);
void rtTweenCar(Car *car, s16 (*m)[3], Vec3 *pos);
void rtTweenMove(NodeMove *node, s32 shift, Vec3 *pos);
void rtTweenTurn(NodeTurn *node, s32 shift, s16 (*m)[3], Vec3 *pos);
void rtTweenScale(s32 up, Vec3 *pos);
/* a model's record was made; the translation of one is loaded */
void rtTweenAdd(void *rec);
void rtTweenLoad(void *rec, MATRIX *m);

#ifdef __cplusplus
}
#endif

#endif
