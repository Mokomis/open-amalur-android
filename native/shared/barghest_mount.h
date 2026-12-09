#ifndef OA_BARGHEST_MOUNT_H
#define OA_BARGHEST_MOUNT_H
#include "x86rt.h"

void oa_barghest_mount_tick(X86Ctx *ctx, int playable);
int oa_barghest_mount_is_active(void);
void oa_barghest_mount_toggle(void);
void oa_barghest_mount_cycle(void);
void oa_barghest_mount_cycle_dir(int delta);
void oa_barghest_mount_set_move_input(int level);
int oa_barghest_mount_jump(void);
int oa_barghest_mount_is_jumping(void);
int oa_barghest_mount_seat_offset(uint32_t transform, float *dx, float *dy, float *dz);
void oa_barghest_mount_apply_pose(uint32_t fab);
float oa_barghest_mount_camera_param(uint32_t param_id, float value);

#endif
