#include "barghest_mount.h"
#include "guest_layout.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#ifdef __ANDROID__
#include <android/log.h>
#define MOUNT_LOG(...) __android_log_print(ANDROID_LOG_INFO, "OAMount", __VA_ARGS__)
#else
#define MOUNT_LOG(...) ((void)0)
#endif

extern void f_00E45C60(X86Ctx *); /* spawn actor at ref actor location (stdcall) */
extern void f_00E42520(X86Ctx *); /* destroy_actor (stdcall) */
extern void f_00F3BCF0(X86Ctx *); /* TransformPart::sync_render_matrix (thiscall) */
extern void f_00F4F6A0(X86Ctx *); /* TransformPart::set_orientation (thiscall) */
extern void f_00E3CE60(X86Ctx *); /* start_secondary_anim_looped */
extern void f_00F34E10(X86Ctx *); /* PartAnimation::reset_to_locomotion (thiscall) */
extern void f_00F34EC0(X86Ctx *); /* PartAnimation::remove_anim (thiscall) */
extern void f_00F5DD50(X86Ctx *); /* TransformPart::set_position (thiscall) */
extern void f_00E3D100(X86Ctx *); /* ACTOR.set_speed_percentage(actor, pct_int) (stdcall) */
extern void f_00E399C0(X86Ctx *); /* ACTOR.is_player_enemy(actor) (stdcall, bool in al) */
extern void f_00E38F50(X86Ctx *); /* ACTOR.is_dead(actor) (stdcall, bool in al) */
extern void f_00E38ED0(X86Ctx *); /* ACTOR.can_be_combat_target(actor) (stdcall, bool in al) */
extern void f_00E39760(X86Ctx *); /* ACTOR.modify_health(actor, float delta) (stdcall) */
extern void f_00F4C470(X86Ctx *); /* PartActor::trigger_knockback(0) (thiscall) */

/* Verified from patch_0.pak symtables 619299776 (simtypes) and 117826706 (motions). */
enum {
    SIMTYPE_BARGHEST_FERAL  = 0x000604b8u, /* barghest_feral (no pet glow) */
    SIMTYPE_BARGHEST_PET    = 0x001eca6bu, /* dlc1_barghest_feral_pet (fallback) */
    SIMTYPE_WOLF_FOREST     = 0x000b70fau, /* wolf_forest (no pet glow) */
    SIMTYPE_WOLF_COMPANION  = 0x0006ae9au, /* dev_sq01_wolf_companion (fallback) */
    SIMTYPE_BEAR_BASIC      = 0x0006b97cu, /* bear_basic (no pet glow) */
    SIMTYPE_BEAR_PET        = 0x001dade2u, /* dlc1_bear_pet (fallback) */
    SIMTYPE_STAG_ANTELOPE   = 0x000321bbu, /* antelope_a */
    SIMTYPE_STAG_ICE        = 0x0027c67fu, /* mit_antelope_ice (fallback) */

    MOTION_MOUNT_IDLE       = 0x0007dabeu, /* universal Idle (Wolf / Antelope / etc.) */
    MOTION_MOUNT_WALK       = 0x000af15bu, /* universal Walk */
    MOTION_WOLF_RUN         = 0x0204e1b1u, /* Wolf_Default: pure Wolf_Run_F_01 */
    MOTION_MOUNT_RUN        = 0x00058f91u, /* universal Run (Antelope_Run / Wolf_Run_F_01) */
    MOTION_MOUNT_POUNCE     = 0x01d2a5cbu, /* Attack_Jump pounce lunge */

    MOTION_PLAYER_RIDE      = 0x00c96e26u  /* DLC1_Player_Sit_In_Throne_Idle / _F */
};

typedef struct {
    uint32_t simtype;
    uint32_t fallback;
    uint32_t idle_motion;
    uint32_t walk_motion;
    uint32_t run_motion;
    uint32_t jump_motion;
    float scale;
    float seat_z;
    float seat_fwd;
    float fwd_offset;
    float spread_yaw;
    float spread_roll;
    uint32_t speed_pct;
} MountPreset;

static const MountPreset kMountPresets[5] = {
    /* 0: unused */
    { 0, 0, 0, 0, 0, 0, 1.0f, 34.0f, 220.0f, 30.0f, 28.0f, 10.0f, 120u },
    /* 1: Barghest (fastest!) */
    { SIMTYPE_BARGHEST_FERAL, SIMTYPE_BARGHEST_PET, MOTION_MOUNT_IDLE, MOTION_MOUNT_WALK, MOTION_MOUNT_RUN, MOTION_MOUNT_RUN,
      1.05f, 57.0f, 220.0f, 28.0f, 34.0f, 13.0f, 160u },
    /* 2: Wolf */
    { SIMTYPE_WOLF_FOREST, SIMTYPE_WOLF_COMPANION, MOTION_MOUNT_IDLE, MOTION_MOUNT_WALK, MOTION_WOLF_RUN, MOTION_MOUNT_POUNCE,
      1.40f, 34.0f, 220.0f, 30.0f, 28.0f, 10.0f, 125u },
    /* 3: Bear */
    { SIMTYPE_BEAR_BASIC, SIMTYPE_BEAR_PET, MOTION_MOUNT_IDLE, MOTION_MOUNT_WALK, MOTION_MOUNT_RUN, MOTION_MOUNT_RUN,
      1.10f, 54.0f, 225.0f, 25.0f, 36.0f, 14.0f, 105u },
    /* 4: Stag (Antelope) */
    { SIMTYPE_STAG_ANTELOPE, SIMTYPE_STAG_ICE, MOTION_MOUNT_IDLE, MOTION_MOUNT_WALK, MOTION_MOUNT_RUN, MOTION_MOUNT_RUN,
      1.30f, 48.0f, 225.0f, 20.0f, 24.0f, 8.0f, 140u },
};

static uint32_t active_player;
static uint32_t active_player_xf;
static uint32_t mount_actor;
static int active_kind;
static uint32_t mount_anim_part;
static int mount_anim_paused;
static unsigned spawn_warmup_ticks;
static uint32_t mount_motion;
static int32_t mount_anim_handle = -1;
static uint32_t rider_motion;
static int32_t rider_anim_handle = -1;
static float prev_x, prev_y;
static int has_prev_pos;
static uint64_t prev_ns;
static unsigned poll_ticks;
static int requested_kind;
static int requested_sit = 1;
static uint32_t requested_rider_motion = MOTION_PLAYER_RIDE;
static float requested_seat_z = 34.0f;
static float requested_seat_fwd = 220.0f;
static float requested_fwd_offset = 30.0f;
static float requested_mount_scale = 1.40f;
static uint32_t requested_speed_pct = 220u;
static uint32_t applied_speed_pct = 100u;
static float requested_lean_deg = 38.0f;
static float current_lean_deg = 0.0f;
static float requested_spread_yaw = 28.0f;
static float requested_spread_roll = 10.0f;
static int requested_spread_qmode = 3; /* 3=bq*conj(qrot), DirectX row-vector */
static int requested_lat_axis = 1; /* 1 = Y is lateral */
static float requested_hip_z_max = 113.0f;
static float requested_lat_min = 8.0f;
static float requested_pivot_fwd = -247.3f;
static float requested_pivot_z = 108.3f;

typedef struct {
    uint32_t fab;
    uint32_t base;
    uint32_t end;
    uint32_t count;
} PoseRange;

static PoseRange active_pose_ranges[32];
static uint32_t active_pose_range_count;
static uint32_t active_player_root_fab;
static int last_pose_was_seated;
static uint32_t mount_pose_base;
static uint32_t mount_pose_count;
static uint32_t mount_root_fab;
static uint32_t mount_saddle_bone;
static unsigned mount_saddle_wait;
static uint8_t mount_centerline[256];
static int mount_has_centerline;
static float mount_spine_rest_x;
static float mount_spine_rest_z;
static int mount_spine_has_rest;
static float mount_bob_x;
static float mount_bob_y;
static float mount_bob_z;
static int jump_active;
static uint64_t jump_start_ns;
static float jump_z;
static float smooth_speed;
static float fast_speed;
static float last_inst_speed;
static int move_input_level;
static int move_input_seen;
static int fab_log_done;
static unsigned sit_dump_ticks;
static int ever_seated;
static unsigned unseated_ticks;
static unsigned sit_retry_count;
static uint64_t next_sit_retry_ns;
static uint64_t mount_spawn_ns;
static int orphan_sweep_done;
static int stuck_pose_checked;
static int tuning_loaded_kind = -1;

static void quat_mul(const float a[4], const float b[4], float out[4])
{
    /* xyzw convention */
    out[0] = a[3]*b[0] + a[0]*b[3] + a[1]*b[2] - a[2]*b[1];
    out[1] = a[3]*b[1] - a[0]*b[2] + a[1]*b[3] + a[2]*b[0];
    out[2] = a[3]*b[2] + a[0]*b[1] - a[1]*b[0] + a[2]*b[3];
    out[3] = a[3]*b[3] - a[0]*b[0] - a[1]*b[1] - a[2]*b[2];
}

static void quat_rot_vec(const float q[4], const float v[3], float out[3])
{
    float tx = 2.0f * (q[1]*v[2] - q[2]*v[1]);
    float ty = 2.0f * (q[2]*v[0] - q[0]*v[2]);
    float tz = 2.0f * (q[0]*v[1] - q[1]*v[0]);
    out[0] = v[0] + q[3]*tx + (q[1]*tz - q[2]*ty);
    out[1] = v[1] + q[3]*ty + (q[2]*tx - q[0]*tz);
    out[2] = v[2] + q[3]*tz + (q[0]*ty - q[1]*tx);
}

static void quat_axis_angle(float ax, float ay, float az, float deg, float out[4])
{
    float rad = deg * (3.14159265358979323846f / 180.0f) * 0.5f;
    float s = sinf(rad);
    out[0] = ax * s;
    out[1] = ay * s;
    out[2] = az * s;
    out[3] = cosf(rad);
}

static void transform_seated_bone(uint32_t bone_xf, int is_back_weapon)
{
    float px = ldf(bone_xf + MOUNT_BONE_POS);
    float py = ldf(bone_xf + MOUNT_BONE_POS + 4u);
    float pz = ldf(bone_xf + MOUNT_BONE_POS + 8u);
    /* Only modify bones that are actually in the seated throne pose (x < -100). */
    if (px > -100.0f) return;

    int do_rot = 0;
    float qrot[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    float piv[3] = { 0.0f, 0.0f, 0.0f };
    if (is_back_weapon) {
        /* Pitch back-sheathed weapons flatter & lift them slightly so long blades,
         * hammers, staves, and bows clear the mount's spine at idle and gallop. */
        float extra_pitch = 24.0f * (1.0f - 0.35f * (current_lean_deg / 38.0f));
        float total_pitch = current_lean_deg + extra_pitch;
        quat_axis_angle(0.0f, 1.0f, 0.0f, total_pitch, qrot);
        piv[0] = requested_pivot_fwd;
        piv[1] = 0.0f;
        piv[2] = requested_pivot_z;
        do_rot = 1;
    } else if (pz > requested_hip_z_max) {
        /* Upper body: smooth forward riding lean around waist/pelvis pivot. */
        float lean = current_lean_deg;
        if (fabsf(lean) >= 0.25f) {
            quat_axis_angle(0.0f, 1.0f, 0.0f, lean, qrot);
            piv[0] = requested_pivot_fwd;
            piv[1] = 0.0f;
            piv[2] = requested_pivot_z;
            do_rot = 1;
        }
    } else {
        /* Lower body: hip-socket leg splay around the wolf's sides. */
        float yaw = requested_spread_yaw;
        float roll = requested_spread_roll;
        float lat = (requested_lat_axis == 0) ? px : py;
        if ((yaw != 0.0f || roll != 0.0f) && fabsf(lat) >= requested_lat_min) {
            float side = (lat >= 0.0f) ? 1.0f : -1.0f;
            float qyaw[4], qroll[4];
            quat_axis_angle(0.0f, 0.0f, 1.0f, side * yaw, qyaw);
            if (requested_lat_axis == 0)
                quat_axis_angle(0.0f, 1.0f, 0.0f, side * roll, qroll);
            else
                quat_axis_angle(1.0f, 0.0f, 0.0f, side * roll, qroll);
            quat_mul(qyaw, qroll, qrot);
            if (requested_lat_axis == 0) {
                piv[0] = side * requested_lat_min; piv[1] = requested_pivot_fwd; piv[2] = requested_pivot_z;
            } else {
                piv[0] = requested_pivot_fwd; piv[1] = side * requested_lat_min; piv[2] = requested_pivot_z;
            }
            do_rot = 1;
        }
    }

    float nx = px, ny = py, nz = pz;
    if (do_rot) {
        float rel[3] = { px - piv[0], py - piv[1], pz - piv[2] };
        float rrel[3];
        quat_rot_vec(qrot, rel, rrel);
        nx = piv[0] + rrel[0];
        ny = piv[1] + rrel[1];
        nz = piv[2] + rrel[2];

        float bq[4] = {
            ldf(bone_xf + MOUNT_BONE_QUAT),
            ldf(bone_xf + MOUNT_BONE_QUAT + 4u),
            ldf(bone_xf + MOUNT_BONE_QUAT + 8u),
            ldf(bone_xf + MOUNT_BONE_QUAT + 12u)
        };
        float cq[4] = { -qrot[0], -qrot[1], -qrot[2], qrot[3] };
        float nq[4];
        int qm = requested_spread_qmode;
        if (qm == 1)      quat_mul(bq, qrot, nq);
        else if (qm == 2) quat_mul(cq, bq, nq);
        else if (qm == 3) quat_mul(bq, cq, nq);
        else              quat_mul(qrot, bq, nq);
        stf(bone_xf + MOUNT_BONE_QUAT,       nq[0]);
        stf(bone_xf + MOUNT_BONE_QUAT + 4u,  nq[1]);
        stf(bone_xf + MOUNT_BONE_QUAT + 8u,  nq[2]);
        stf(bone_xf + MOUNT_BONE_QUAT + 12u, nq[3]);
    }
    /* Cancel the throne-sit clip's baked -247cm X offset right in bone space
     * so skeleton hurtboxes, combat hit-checks, and visuals all align at X=0,
     * and follow the mount's saddle spine surge & sway in lockstep. */
    float bx_off = is_back_weapon ? -8.0f : 0.0f;
    float bz_off = is_back_weapon ? 14.0f : 0.0f;
    stf(bone_xf + MOUNT_BONE_POS,      nx + requested_seat_fwd + mount_bob_x + bx_off);
    stf(bone_xf + MOUNT_BONE_POS + 4u, ny + mount_bob_y);
    stf(bone_xf + MOUNT_BONE_POS + 8u, nz + bz_off);
}

static void sample_mount_saddle_live(float dt)
{
    if (!mount_spine_has_rest || !mount_pose_base || mount_saddle_bone >= mount_pose_count)
        return;
    uint32_t bo = mount_pose_base + mount_saddle_bone * MOUNT_BONE_STRIDE + MOUNT_BONE_POS;
    float spine_x = ldf(bo);
    float spine_y = ldf(bo + 4u);
    float spine_z = ldf(bo + 8u);

    /* Slow dt-normalized X baseline so idle<->run mean shift never drifts,
     * while fast gallop stride surge locks 1:1 with zero frame lag. */
    float base_a = 1.0f - expf(-1.8f * dt);
    mount_spine_rest_x += (spine_x - mount_spine_rest_x) * base_a;
    float dx = (spine_x - mount_spine_rest_x) * requested_mount_scale;
    if (dx < -35.0f) dx = -35.0f;
    if (dx > 35.0f) dx = 35.0f;
    mount_bob_x += (dx - mount_bob_x) * (1.0f - expf(-12.0f * dt));

    float dy = spine_y * requested_mount_scale;
    if (dy < -80.0f) dy = -80.0f;
    if (dy > 80.0f) dy = 80.0f;
    mount_bob_y += (dy - mount_bob_y) * (1.0f - expf(-20.0f * dt));

    float dz = (spine_z - mount_spine_rest_z) * requested_mount_scale;
    if (dz < -35.0f) dz = -35.0f;
    if (dz > 35.0f) dz = 35.0f;
    mount_bob_z += (dz - mount_bob_z) * (1.0f - expf(-18.0f * dt));
}

static void rotate_attached_weapon_fab(uint32_t base, uint32_t count)
{
    /* Rotate around local Y (normal to the player's back) so any back-sheathed
     * weapon lays horizontally left-to-right across the mid-back. */
    float qrot[4];
    quat_axis_angle(0.0f, 1.0f, 0.0f, 84.0f, qrot);
    float cq[4] = { -qrot[0], -qrot[1], -qrot[2], qrot[3] };
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t bone_xf = base + i * MOUNT_BONE_STRIDE;
        float bq[4] = {
            ldf(bone_xf + MOUNT_BONE_QUAT),
            ldf(bone_xf + MOUNT_BONE_QUAT + 4u),
            ldf(bone_xf + MOUNT_BONE_QUAT + 8u),
            ldf(bone_xf + MOUNT_BONE_QUAT + 12u)
        };
        float nq[4];
        quat_mul(bq, cq, nq);
        stf(bone_xf + MOUNT_BONE_QUAT,       nq[0]);
        stf(bone_xf + MOUNT_BONE_QUAT + 4u,  nq[1]);
        stf(bone_xf + MOUNT_BONE_QUAT + 8u,  nq[2]);
        stf(bone_xf + MOUNT_BONE_QUAT + 12u, nq[3]);
    }
}

void oa_barghest_mount_apply_pose(uint32_t fab)
{
    uint32_t root = __atomic_load_n(&active_player_root_fab, __ATOMIC_RELAXED);
    if (!root || fab != root) return;
    uint32_t nr = __atomic_load_n(&active_pose_range_count, __ATOMIC_RELAXED);
    if (!nr || active_pose_ranges[0].count < 2u) return;
    float raw_pelvis_x = ldf(active_pose_ranges[0].base + MOUNT_BONE_STRIDE + MOUNT_BONE_POS);
    int seated = (raw_pelvis_x < -100.0f);
    __atomic_store_n(&last_pose_was_seated, seated, __ATOMIC_RELAXED);
    if (!seated) return;
    for (uint32_t r = 0; r < nr; ++r) {
        uint32_t base = active_pose_ranges[r].base;
        uint32_t count = active_pose_ranges[r].count;
        if (r > 0u && count <= 8u) {
            float b0x = ldf(base + MOUNT_BONE_POS);
            float b0y = ldf(base + MOUNT_BONE_POS + 4u);
            float b0z = ldf(base + MOUNT_BONE_POS + 8u);
            if (fabsf(b0x) < 20.0f && fabsf(b0y) < 20.0f && fabsf(b0z) < 60.0f) {
                uint32_t wfab = active_pose_ranges[r].fab;
                uint32_t pbone = wfab ? ld32(wfab + MOUNT_FAB_ATTACH_BONE) : 0u;
                if (pbone > 0u && pbone < active_pose_ranges[0].count) {
                    /* Drop the weapon's parent attachment bone from upper shoulder
                     * down to mid-back and shift left so the weapon's midpoint
                     * centers across the spine. */
                    uint32_t pxf = active_pose_ranges[0].base + pbone * MOUNT_BONE_STRIDE;
                    stf(pxf + MOUNT_BONE_POS + 4u, ldf(pxf + MOUNT_BONE_POS + 4u) - 18.0f);
                    stf(pxf + MOUNT_BONE_POS + 8u, ldf(pxf + MOUNT_BONE_POS + 8u) - 22.0f);
                }
                rotate_attached_weapon_fab(base, count);
                continue;
            }
        }
        for (uint32_t i = 0; i < count; ++i)
            transform_seated_bone(base + i * MOUNT_BONE_STRIDE, 0);
    }
}

static uint32_t active_part(uint32_t owner, unsigned type);

static void add_fab_pose_range(uint32_t fab, uint32_t *out_n)
{
    if (!fab || *out_n >= 32u) return;
    uint32_t ptr = ld32(fab + MOUNT_FAB_POSE_PTR);
    uint32_t cnt = ld32(fab + MOUNT_FAB_POSE_COUNT);
    if (!ptr || cnt == 0u || cnt > 256u) return;
    active_pose_ranges[*out_n].fab = fab;
    active_pose_ranges[*out_n].base = ptr;
    active_pose_ranges[*out_n].end = ptr + cnt * MOUNT_BONE_STRIDE;
    active_pose_ranges[*out_n].count = cnt;
    (*out_n)++;
}

static void collect_fab_tree(uint32_t fab, uint32_t fabs_arr, uint32_t total,
                             uint32_t *out_n, int depth)
{
    if (!fab || depth > 3 || *out_n >= 32u) return;
    add_fab_pose_range(fab, out_n);
    uint32_t children = ld32(fab + FAB_CHILDREN);
    uint32_t ccount = ld32(fab + FAB_CHILD_COUNT);
    for (uint32_t i = 0; children && i < ccount && *out_n < 32u; ++i) {
        uint32_t ch = ld32(children + i * 4u);
        if (ch >= 2u && ch < total)
            collect_fab_tree(ld32(fabs_arr + ch * 4u), fabs_arr, total, out_n, depth + 1);
    }
}

static void refresh_player_fabs(uint32_t player)
{
    uint32_t render = active_part(player, MOUNT_RENDER_PART);
    if (!render) { __atomic_store_n(&active_pose_range_count, 0u, __ATOMIC_RELAXED); return; }
    uint32_t handle = ld32(render + MOUNT_RENDER_FAB_HANDLE);
    uint32_t mgr = ld32(MOUNT_RENDER_MGR_PTR);
    if (!mgr || handle < 2u || handle >= ld32(mgr + MOUNT_RENDER_MGR_FAB_COUNT)) {
        __atomic_store_n(&active_pose_range_count, 0u, __ATOMIC_RELAXED);
        return;
    }
    uint32_t fabs_arr = ld32(mgr + MOUNT_RENDER_MGR_FABS);
    uint32_t root_fab = fabs_arr ? ld32(fabs_arr + handle * 4u) : 0u;
    if (!root_fab) { __atomic_store_n(&active_pose_range_count, 0u, __ATOMIC_RELAXED); return; }

    uint32_t out_n = 0;
    uint32_t total = ld32(mgr + MOUNT_RENDER_MGR_FAB_COUNT);
    collect_fab_tree(root_fab, fabs_arr, total, &out_n, 0);
    __atomic_store_n(&active_pose_range_count, out_n, __ATOMIC_RELAXED);
    __atomic_store_n(&active_player_root_fab, root_fab, __ATOMIC_RELAXED);
    if (!fab_log_done) {
        fab_log_done = 1;
        MOUNT_LOG("pose_ranges root=%08x cached=%u", root_fab, out_n);
    }
}

int oa_barghest_mount_is_active(void)
{
    return __atomic_load_n(&active_player_xf, __ATOMIC_RELAXED) != 0u;
}

static int read_selected_kind(const char *root)
{
    char path[2048];
    if (snprintf(path, sizeof path, "%s/barghest-mount-selected", root) < (int)sizeof path) {
        FILE *f = fopen(path, "r");
        int ch = f ? fgetc(f) : EOF;
        if (f) fclose(f);
        if (ch >= '1' && ch <= '4') return ch - '0';
    }
    return 4; /* default: Stag */
}

void oa_barghest_mount_toggle(void)
{
    const char *root = getenv("OA_OFFLINE_ROOT");
    if (!root) return;
    char path[2048];
    if (snprintf(path, sizeof path, "%s/barghest-mount", root) >= (int)sizeof path) return;
    if (oa_barghest_mount_is_active()) {
        remove(path);
    } else {
        int kind = read_selected_kind(root);
        FILE *f = fopen(path, "w");
        if (f) {
            fprintf(f, "%d\n", kind);
            fclose(f);
        }
    }
    poll_ticks = 99u;
}

void oa_barghest_mount_cycle_dir(int delta)
{
    const char *root = getenv("OA_OFFLINE_ROOT");
    if (!root) return;
    static const int order[4] = { 4, 2, 1, 3 }; /* Stag -> Wolf -> Barghest -> Bear */
    int cur = read_selected_kind(root);
    int next = 4;
    int step = (delta < 0) ? 3 : 1;
    for (int i = 0; i < 4; ++i) {
        if (order[i] == cur) { next = order[(i + step) & 3]; break; }
    }
    char path[2048];
    if (snprintf(path, sizeof path, "%s/barghest-mount-selected", root) < (int)sizeof path) {
        FILE *f = fopen(path, "w");
        if (f) { fprintf(f, "%d\n", next); fclose(f); }
    }
    if (oa_barghest_mount_is_active() &&
        snprintf(path, sizeof path, "%s/barghest-mount", root) < (int)sizeof path) {
        FILE *f = fopen(path, "w");
        if (f) { fprintf(f, "%d\n", next); fclose(f); }
    }
    MOUNT_LOG("cycle_mount %d -> %d", cur, next);
    poll_ticks = 99u;
}

void oa_barghest_mount_cycle(void)
{
    oa_barghest_mount_cycle_dir(1);
}

void oa_barghest_mount_set_move_input(int level)
{
    if (level < 0) level = 0;
    if (level > 2) level = 2;
    __atomic_store_n(&move_input_level, level, __ATOMIC_RELAXED);
    __atomic_store_n(&move_input_seen, 1, __ATOMIC_RELAXED);
}

float oa_barghest_mount_camera_param(uint32_t param_id, float value)
{
    static int logged_min, logged_max;
    if (param_id == 0x00308232u) {
        if (!logged_min) {
            logged_min = 1;
            MOUNT_LOG("cam_param 0x00308232 orig=%.4f", value);
        }
        return (fabsf(value) < 3.2f) ? -1.4835f : -85.0f;
    }
    if (param_id == 0x00336100u) {
        if (!logged_max) {
            logged_max = 1;
            MOUNT_LOG("cam_param 0x00336100 orig=%.4f", value);
        }
        return (fabsf(value) < 3.2f) ? 1.4835f : 85.0f;
    }
    return value;
}

static int player_is_seated(void)
{
    return __atomic_load_n(&last_pose_was_seated, __ATOMIC_RELAXED);
}

static uint64_t mount_now_ns(void);

int oa_barghest_mount_jump(void)
{
    if (!oa_barghest_mount_is_active()) return 0;
    if (__atomic_load_n(&jump_active, __ATOMIC_RELAXED)) return 1;
    jump_start_ns = mount_now_ns();
    jump_z = 0.0f;
    __atomic_store_n(&jump_active, 1, __ATOMIC_RELAXED);
    MOUNT_LOG("mount_jump start");
    return 1;
}

int oa_barghest_mount_is_jumping(void)
{
    return __atomic_load_n(&jump_active, __ATOMIC_RELAXED) != 0;
}

int oa_barghest_mount_seat_offset(uint32_t transform, float *dx, float *dy, float *dz)
{
    uint32_t xf = __atomic_load_n(&active_player_xf, __ATOMIC_RELAXED);
    if (!xf || transform != xf) return 0;
    if (!player_is_seated()) return 0;
    *dx = 0.0f;
    *dy = 0.0f;
    *dz = requested_seat_z + mount_bob_z + jump_z;
    return 1;
}

static uint64_t mount_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static uint32_t local_player_actor(void)
{
    uint32_t manager = ld32(MOUNT_PLAYER_MANAGER);
    if (!manager) return 0;
    uint32_t list = manager + MOUNT_PLAYER_LIST;
    uint32_t count = ld32(list + MOUNT_PLAYER_LIST_COUNT);
    uint32_t entries = ld32(list + MOUNT_PLAYER_LIST_ENTRIES);
    for (uint32_t i = 0; entries && i < count; ++i) {
        uint32_t player = ld32(entries + 4u * i);
        if (player && ld32(player + PLAYER_LOCAL_SLOT) == 0)
            return ld32(player + PLAYER_ACTOR);
    }
    return 0;
}

static uint32_t active_part(uint32_t owner, unsigned type)
{
    uint32_t manager = ld32(GUEST_ENTITY_MANAGER_PTR);
    if (!manager || !(owner & ENTITY_ID_SERIAL_MASK)) return 0;
    uint32_t pool = manager + ENTITY_MANAGER_POOL;
    uint32_t slot = owner & ENTITY_ID_INDEX_MASK;
    uint32_t ids = ld32(pool + ENTITY_POOL_IDS);
    uint32_t entities = ld32(pool + ENTITY_POOL_ENTITIES);
    if (!ids || !entities || slot >= ld32(pool + ENTITY_POOL_COUNT) ||
        ld32(ids + 4u * slot) != owner)
        return 0;
    uint32_t entity = ld32(entities + 4u * slot);
    if (!entity || !(ld8(entity + ENTITY_FLAGS) & ENTITY_FLAG_ACTIVE))
        return 0;
    uint32_t part = ld32(entity + ENTITY_COMPONENTS + 4u * type);
    return part && (ld8(part + COMPONENT_FLAGS) & COMPONENT_FLAG_ACTIVE) &&
           ld32(part + COMPONENT_OWNER) == owner ? part : 0;
}

static uint32_t spawn_pet_at_actor(X86Ctx *ctx, uint32_t simtype, uint32_t ref_actor)
{
    X86Ctx saved = *ctx;
    uint32_t stack = (ctx->esp - 128u) & ~15u;
    uint32_t out_ptr = stack + 48u;
    uint32_t sim_ptr = stack + 52u;
    st32(out_ptr, 0);
    st32(sim_ptr, simtype);
    st32(stack, 0);
    st32(stack + 4u, out_ptr);
    st32(stack + 8u, sim_ptr);
    st32(stack + 12u, ref_actor);
    ctx->esp = stack;
    f_00E45C60(ctx);
    uint32_t spawned = ld32(out_ptr);
    *ctx = saved;
    return spawned;
}

static void destroy_pet(X86Ctx *ctx, uint32_t actor)
{
    if (!actor) return;
    X86Ctx saved = *ctx;
    uint32_t stack = (ctx->esp - 128u) & ~15u;
    uint32_t out_ptr = stack + 48u;
    st32(out_ptr, 0);
    st32(stack, 0);
    st32(stack + 4u, out_ptr);
    st32(stack + 8u, actor);
    ctx->esp = stack;
    f_00E42520(ctx);
    *ctx = saved;
}

static void warp_actor(X86Ctx *ctx, uint32_t transform, float x, float y, float z)
{
    X86Ctx saved = *ctx;
    uint32_t stack = (ctx->esp - 128u) & ~15u;
    uint32_t point = stack + 48u;
    stf(point, x);
    stf(point + MOUNT_VECTOR_Y, y);
    stf(point + MOUNT_VECTOR_Z, z);
    st32(stack, 0);
    st32(stack + 4u, point);
    ctx->ecx = transform;
    ctx->esp = stack;
    f_00F5DD50(ctx);
    *ctx = saved;
}

static void copy_orientation(X86Ctx *ctx, uint32_t dst_transform, uint32_t src_transform)
{
    uint32_t orientation = ld32(src_transform + MOUNT_TRANSFORM_ORIENTATION);
    if (!orientation) return;
    X86Ctx saved = *ctx;
    uint32_t stack = (ctx->esp - 128u) & ~15u;
    st32(stack, 0);
    st32(stack + 4u, orientation);
    st32(stack + 8u, ld32(dst_transform + MOUNT_TRANSFORM_SCALE));
    ctx->ecx = dst_transform;
    ctx->esp = stack;
    f_00F4F6A0(ctx);
    *ctx = saved;
}

static void sync_render_matrix(X86Ctx *ctx, uint32_t transform)
{
    X86Ctx saved = *ctx;
    uint32_t stack = (ctx->esp - 128u) & ~15u;
    st32(stack, 0);
    ctx->ecx = transform;
    ctx->esp = stack;
    f_00F3BCF0(ctx);
    *ctx = saved;
}

static void set_looped_clip(X86Ctx *ctx, uint32_t actor, uint32_t motion,
                            uint32_t *cur_motion, int32_t *cur_handle)
{
    if (*cur_motion == motion)
        return;
    X86Ctx saved = *ctx;
    uint32_t stack = (ctx->esp - 128u) & ~15u;
    int32_t old_handle = *cur_handle;
    int32_t new_handle = -1;
    /* Start the new clip BEFORE removing the old one so the mount blends
     * smoothly without a 1-frame empty-clip pose reset/flash! */
    if (motion && actor) {
        ctx->esp = stack;
        st32(stack, 0);
        st32(stack + 4u, actor);
        st32(stack + 8u, stack + 16u);
        st32(stack + 16u, motion);
        f_00E3CE60(ctx);
        new_handle = (int32_t)ctx->eax;
        *ctx = saved;
        MOUNT_LOG("clip actor=%08x motion=%08x handle=%d", actor, motion, new_handle);
    }
    if (old_handle >= 0) {
        uint32_t anim = active_part(actor, MOUNT_ANIMATION_PART);
        if (anim) {
            ctx->ecx = anim;
            ctx->esp = stack;
            st32(stack, 0);
            st32(stack + 4u, (uint32_t)old_handle);
            f_00F34EC0(ctx);
            *ctx = saved;
        }
    }
    *cur_motion = (motion && new_handle < 0) ? 0u : motion;
    *cur_handle = new_handle;
}

static void set_speed_percentage(X86Ctx *ctx, uint32_t actor, uint32_t pct)
{
    (void)ctx;
    if (!actor) return;
    uint32_t motion = active_part(actor, MOUNT_MOTION_PART);
    if (!motion) return;
    stf(motion + MOUNT_MOTION_SPEED_SCALE, (float)pct * 0.01f);
    applied_speed_pct = pct;
}

static void refresh_mount_bob(uint32_t m_actor)
{
    uint32_t render = active_part(m_actor, MOUNT_RENDER_PART);
    if (!render) { mount_bob_z = 0.0f; return; }
    uint32_t handle = ld32(render + MOUNT_RENDER_FAB_HANDLE);
    uint32_t mgr = ld32(MOUNT_RENDER_MGR_PTR);
    if (!mgr || handle < 2u || handle >= ld32(mgr + MOUNT_RENDER_MGR_FAB_COUNT)) {
        mount_bob_z = 0.0f;
        return;
    }
    uint32_t fabs_arr = ld32(mgr + MOUNT_RENDER_MGR_FABS);
    uint32_t root_fab = fabs_arr ? ld32(fabs_arr + handle * 4u) : 0u;
    if (!root_fab) { mount_root_fab = 0; mount_bob_z = 0.0f; return; }
    mount_root_fab = root_fab;
    mount_pose_base = ld32(root_fab + MOUNT_FAB_POSE_PTR);
    mount_pose_count = ld32(root_fab + MOUNT_FAB_POSE_COUNT);
    if (!mount_pose_base || mount_pose_count < 2u || mount_pose_count > 256u) {
        mount_bob_z = 0.0f;
        return;
    }
    if (!mount_has_centerline) {
        /* Wait until the skeleton pose buffer is actually populated (non-zero
         * lateral limb bones exist) before marking centerline vertebrae. */
        int has_limbs = 0;
        for (uint32_t bi = 1u; bi < mount_pose_count && bi < 256u; ++bi) {
            uint32_t bo = mount_pose_base + bi * MOUNT_BONE_STRIDE + MOUNT_BONE_POS;
            if (fabsf(ldf(bo + 4u)) > 10.0f) { has_limbs = 1; break; }
        }
        if (!has_limbs) return;
        for (uint32_t bi = 0; bi < mount_pose_count && bi < 256u; ++bi) {
            uint32_t bo = mount_pose_base + bi * MOUNT_BONE_STRIDE + MOUNT_BONE_POS;
            float by = ldf(bo + 4u);
            mount_centerline[bi] = (bi >= 1u && fabsf(by) < 4.0f) ? 1u : 0u;
        }
        mount_has_centerline = 1;
    }
    if (!mount_spine_has_rest) {
        /* Wait until the mount's idle animation is actually playing (past T-pose
         * warmup) before picking the animated centerline saddle vertebra! */
        if (spawn_warmup_ticks > 0u || ++mount_saddle_wait < 18u) {
            mount_bob_x = 0.0f;
            mount_bob_y = 0.0f;
            mount_bob_z = 0.0f;
            return;
        }
        float target_x = (requested_mount_scale > 0.1f)
                         ? (-requested_fwd_offset / requested_mount_scale) : 0.0f;
        uint32_t best_bi = 1u;
        float best_dist = 1e9f;
        for (uint32_t bi = 1u; bi < mount_pose_count && bi < 256u; ++bi) {
            if (!mount_centerline[bi]) continue;
            uint32_t bo = mount_pose_base + bi * MOUNT_BONE_STRIDE + MOUNT_BONE_POS;
            float bx = ldf(bo);
            float bz = ldf(bo + 8u);
            if (bz < 50.0f || bz > 220.0f) continue;
            float d = fabsf(bx - target_x);
            if (d < best_dist) {
                best_dist = d;
                best_bi = bi;
            }
        }
        uint32_t bo = mount_pose_base + best_bi * MOUNT_BONE_STRIDE + MOUNT_BONE_POS;
        float bx = ldf(bo);
        float bz = ldf(bo + 8u);
        if (bz > 5.0f && bz < 220.0f) {
            mount_saddle_bone = best_bi;
            mount_spine_rest_x = bx;
            mount_spine_rest_z = bz;
            mount_spine_has_rest = 1;
            MOUNT_LOG("saddle_bone=%u target_x=%.1f pos=(%.1f, %.1f, %.1f) count=%u",
                      best_bi, target_x, bx, ldf(bo + 4u), bz, mount_pose_count);
        }
    }
    /* Saddle live sampling now runs once per tick with real tick_dt in oa_barghest_mount_tick. */
}

static void dismount(X86Ctx *ctx, const char *reason)
{
    if (!mount_actor && rider_anim_handle < 0) return;
    MOUNT_LOG("dismount reason=%s mount=%08x player=%08x", reason, mount_actor, active_player);
    __atomic_store_n(&active_player_xf, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&active_pose_range_count, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&active_player_root_fab, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&last_pose_was_seated, 0, __ATOMIC_RELAXED);
    mount_root_fab = 0;
    mount_pose_base = 0;
    mount_pose_count = 0;
    mount_saddle_bone = 0;
    mount_saddle_wait = 0;
    mount_has_centerline = 0;
    mount_spine_has_rest = 0;
    mount_bob_x = 0.0f;
    mount_bob_y = 0.0f;
    mount_bob_z = 0.0f;
    __atomic_store_n(&jump_active, 0, __ATOMIC_RELAXED);
    jump_z = 0.0f;
    smooth_speed = 0.0f;
    fast_speed = 0.0f;
    last_inst_speed = 0.0f;
    current_lean_deg = 0.0f;
    fab_log_done = 0;
    sit_dump_ticks = 0;
    ever_seated = 0;
    unseated_ticks = 0;
    sit_retry_count = 0;
    next_sit_retry_ns = 0;
    mount_spawn_ns = 0;
    if (active_player) {
        set_speed_percentage(ctx, active_player, 100u);
        set_looped_clip(ctx, active_player, 0, &rider_motion, &rider_anim_handle);
        /* Reset PartAnimation cleanly back to normal standing locomotion. */
        uint32_t panim = active_part(active_player, MOUNT_ANIMATION_PART);
        if (panim) {
            X86Ctx saved = *ctx;
            uint32_t stack = (ctx->esp - 64u) & ~15u;
            ctx->ecx = panim;
            ctx->esp = stack;
            st32(stack, 0);
            f_00F34E10(ctx);
            *ctx = saved;
        }
        uint32_t pxf = active_part(active_player, MOUNT_TRANSFORM_PART);
        if (pxf) sync_render_matrix(ctx, pxf);
    }
    if (mount_actor) {
        if (mount_anim_part && mount_anim_paused)
            st8(mount_anim_part + COMPONENT_FLAGS, (uint8_t)(ld8(mount_anim_part + COMPONENT_FLAGS) | COMPONENT_FLAG_ACTIVE));
        uint32_t mxf = active_part(mount_actor, MOUNT_TRANSFORM_PART);
        if (mxf) {
            warp_actor(ctx, mxf, 0.0f, 0.0f, -50000.0f);
            sync_render_matrix(ctx, mxf);
        }
        uint32_t mact = active_part(mount_actor, MOUNT_ACTOR_PART);
        if (mact) st8(mact + COMPONENT_FLAGS, (uint8_t)(ld8(mact + COMPONENT_FLAGS) & ~COMPONENT_FLAG_ACTIVE));
        uint32_t mren = active_part(mount_actor, MOUNT_RENDER_PART);
        if (mren) st8(mren + COMPONENT_FLAGS, (uint8_t)(ld8(mren + COMPONENT_FLAGS) & ~COMPONENT_FLAG_ACTIVE));
        destroy_pet(ctx, mount_actor);
    }
    mount_actor = 0;
    mount_anim_part = 0;
    mount_anim_paused = 0;
    mount_motion = 0;
    mount_anim_handle = -1;
    active_player = 0;
    active_kind = 0;
    rider_motion = 0;
    rider_anim_handle = -1;
    has_prev_pos = 0;
    stuck_pose_checked = 0;
}

static void poll_control_files(void)
{
    const char *root = getenv("OA_OFFLINE_ROOT");
    if (!root) return;
    char path[2048];
    if (snprintf(path, sizeof path, "%s/barghest-mount", root) < (int)sizeof path) {
        FILE *f = fopen(path, "r");
        int ch = f ? fgetc(f) : EOF;
        if (f) fclose(f);
        requested_kind = (ch >= '1' && ch <= '4') ? (ch - '0') : 0;
    }
    if (!requested_kind || requested_kind == tuning_loaded_kind)
        return;
    tuning_loaded_kind = requested_kind;
    const MountPreset *preset = &kMountPresets[(requested_kind >= 1 && requested_kind <= 4) ? requested_kind : 2];
    if (snprintf(path, sizeof path, "%s/barghest-mount-sit", root) < (int)sizeof path) {
        FILE *f = fopen(path, "r");
        int ch = f ? fgetc(f) : EOF;
        if (f) fclose(f);
        requested_sit = (ch == '0') ? 0 : 1;
    }
    if (snprintf(path, sizeof path, "%s/barghest-mount-z", root) < (int)sizeof path) {
        FILE *f = fopen(path, "r");
        float zval = preset->seat_z;
        if (f) {
            if (fscanf(f, "%f", &zval) != 1 || zval < -100.0f || zval > 200.0f) zval = preset->seat_z;
            fclose(f);
        }
        requested_seat_z = zval;
    }
    if (snprintf(path, sizeof path, "%s/barghest-mount-seat-fwd", root) < (int)sizeof path) {
        FILE *f = fopen(path, "r");
        float sfval = preset->seat_fwd;
        if (f) {
            if (fscanf(f, "%f", &sfval) != 1 || sfval < -300.0f || sfval > 300.0f) sfval = preset->seat_fwd;
            fclose(f);
        }
        requested_seat_fwd = sfval;
    }
    if (snprintf(path, sizeof path, "%s/barghest-mount-spread", root) < (int)sizeof path) {
        FILE *f = fopen(path, "r");
        float yv = preset->spread_yaw, rv = preset->spread_roll;
        int qm = 3;
        if (f) {
            int got = fscanf(f, "%f %f %d", &yv, &rv, &qm);
            if (got < 1 || yv < -90.0f || yv > 90.0f) yv = preset->spread_yaw;
            if (got < 2 || rv < -90.0f || rv > 90.0f) rv = preset->spread_roll;
            if (got < 3 || qm < 0 || qm > 3) qm = 3;
            fclose(f);
        }
        requested_spread_yaw = yv;
        requested_spread_roll = rv;
        requested_spread_qmode = qm;
    }
    if (snprintf(path, sizeof path, "%s/barghest-mount-spread-cfg", root) < (int)sizeof path) {
        FILE *f = fopen(path, "r");
        int la = 1;
        float hzm = 113.0f, lmin = 8.0f, pfwd = -247.3f, pz = 108.3f;
        if (f) {
            if (fscanf(f, "%d %f %f %f %f", &la, &hzm, &lmin, &pfwd, &pz) != 5) {
                la = 1; hzm = 113.0f; lmin = 8.0f; pfwd = -247.3f; pz = 108.3f;
            }
            fclose(f);
        }
        requested_lat_axis = la ? 1 : 0;
        requested_hip_z_max = hzm;
        requested_lat_min = lmin;
        requested_pivot_fwd = pfwd;
        requested_pivot_z = pz;
    }
    if (snprintf(path, sizeof path, "%s/barghest-mount-fwd", root) < (int)sizeof path) {
        FILE *f = fopen(path, "r");
        float fval = preset->fwd_offset;
        if (f) {
            if (fscanf(f, "%f", &fval) != 1 || fval < -250.0f || fval > 250.0f) fval = preset->fwd_offset;
            fclose(f);
        }
        requested_fwd_offset = fval;
    }
    if (snprintf(path, sizeof path, "%s/barghest-mount-scale", root) < (int)sizeof path) {
        FILE *f = fopen(path, "r");
        float sval = preset->scale;
        if (f) {
            if (fscanf(f, "%f", &sval) != 1 || sval < 0.5f || sval > 3.0f) sval = preset->scale;
            fclose(f);
        }
        requested_mount_scale = sval;
    }
    if (snprintf(path, sizeof path, "%s/barghest-mount-speed", root) < (int)sizeof path) {
        FILE *f = fopen(path, "r");
        unsigned spval = preset->speed_pct;
        if (f) {
            if (fscanf(f, "%u", &spval) != 1 || spval < 50u || spval > 500u) spval = preset->speed_pct;
            fclose(f);
        }
        requested_speed_pct = (uint32_t)spval;
    }
    if (snprintf(path, sizeof path, "%s/barghest-mount-lean", root) < (int)sizeof path) {
        FILE *f = fopen(path, "r");
        float lval = 38.0f;
        if (f) {
            if (fscanf(f, "%f", &lval) != 1 || lval < -45.0f || lval > 65.0f) lval = 38.0f;
            fclose(f);
        }
        requested_lean_deg = lval;
    }
    if (snprintf(path, sizeof path, "%s/barghest-mount-motion", root) < (int)sizeof path) {
        FILE *f = fopen(path, "r");
        unsigned mval = MOTION_PLAYER_RIDE;
        if (f) {
            if (fscanf(f, "%x", &mval) != 1) mval = MOTION_PLAYER_RIDE;
            fclose(f);
        }
        requested_rider_motion = (uint32_t)mval;
    }
}

static uint64_t next_fail_log_ns;

static void reset_stuck_seated_pose(X86Ctx *ctx, uint32_t player)
{
    uint32_t render = active_part(player, MOUNT_RENDER_PART);
    if (!render) return;
    uint32_t handle = ld32(render + MOUNT_RENDER_FAB_HANDLE);
    uint32_t mgr = ld32(MOUNT_RENDER_MGR_PTR);
    if (!mgr || handle < 2u || handle >= ld32(mgr + MOUNT_RENDER_MGR_FAB_COUNT)) return;
    uint32_t fabs_arr = ld32(mgr + MOUNT_RENDER_MGR_FABS);
    uint32_t root_fab = fabs_arr ? ld32(fabs_arr + handle * 4u) : 0u;
    if (!root_fab) return;
    uint32_t ptr = ld32(root_fab + MOUNT_FAB_POSE_PTR);
    uint32_t cnt = ld32(root_fab + MOUNT_FAB_POSE_COUNT);
    if (!ptr || cnt < 2u || cnt > 256u) return;
    float pelvis_x = ldf(ptr + MOUNT_BONE_STRIDE + MOUNT_BONE_POS);
    if (pelvis_x >= -100.0f) return;
    uint32_t panim = active_part(player, MOUNT_ANIMATION_PART);
    if (!panim) return;
    X86Ctx saved = *ctx;
    uint32_t stack = (ctx->esp - 64u) & ~15u;
    ctx->ecx = panim;
    ctx->esp = stack;
    st32(stack, 0);
    f_00F34E10(ctx);
    *ctx = saved;
    MOUNT_LOG("reset stuck seated pose on load (pelvis_x=%.1f)", pelvis_x);
}

static void sweep_orphan_mounts(X86Ctx *ctx, uint32_t player)
{
    uint32_t manager = ld32(GUEST_ENTITY_MANAGER_PTR);
    if (!manager) return;
    uint32_t pool = manager + ENTITY_MANAGER_POOL;
    uint32_t ids = ld32(pool + ENTITY_POOL_IDS);
    uint32_t entities = ld32(pool + ENTITY_POOL_ENTITIES);
    uint32_t count = ld32(pool + ENTITY_POOL_COUNT);
    if (!ids || !entities || count > 65536u) return;
    unsigned swept = 0;
    for (uint32_t slot = 0; slot < count; ++slot) {
        uint32_t eid = ld32(ids + 4u * slot);
        if (!eid || eid == player || eid == mount_actor || !(eid & ENTITY_ID_SERIAL_MASK))
            continue;
        uint32_t ent = ld32(entities + 4u * slot);
        if (!ent || !(ld8(ent + ENTITY_FLAGS) & ENTITY_FLAG_ACTIVE))
            continue;
        uint32_t act = ld32(ent + ENTITY_COMPONENTS + 4u * MOUNT_ACTOR_PART);
        uint32_t xf  = ld32(ent + ENTITY_COMPONENTS + 4u * MOUNT_TRANSFORM_PART);
        uint32_t ai  = ld32(ent + ENTITY_COMPONENTS + 4u * MOUNT_AI_PART);
        uint32_t st  = ld32(ent + ENTITY_COMPONENTS + 4u * MOUNT_STATS_PART);
        uint32_t ph  = ld32(ent + ENTITY_COMPONENTS + 4u * MOUNT_PHYSICS_PART);
        if (!act || !xf || !ai || !st || !ph) continue;
        /* Fingerprint of old prototype mounts: Actor+Transform active, AI+Stats+Physics all disabled. */
        if ((ld8(act + COMPONENT_FLAGS) & COMPONENT_FLAG_ACTIVE) &&
            (ld8(xf  + COMPONENT_FLAGS) & COMPONENT_FLAG_ACTIVE) &&
            !(ld8(ai + COMPONENT_FLAGS) & COMPONENT_FLAG_ACTIVE) &&
            !(ld8(st + COMPONENT_FLAGS) & COMPONENT_FLAG_ACTIVE) &&
            !(ld8(ph + COMPONENT_FLAGS) & COMPONENT_FLAG_ACTIVE)) {
            warp_actor(ctx, xf, 0.0f, 0.0f, -50000.0f);
            sync_render_matrix(ctx, xf);
            st8(act + COMPONENT_FLAGS, (uint8_t)(ld8(act + COMPONENT_FLAGS) & ~COMPONENT_FLAG_ACTIVE));
            uint32_t ren = ld32(ent + ENTITY_COMPONENTS + 4u * MOUNT_RENDER_PART);
            if (ren) st8(ren + COMPONENT_FLAGS, (uint8_t)(ld8(ren + COMPONENT_FLAGS) & ~COMPONENT_FLAG_ACTIVE));
            destroy_pet(ctx, eid);
            ++swept;
        }
    }
    if (swept) MOUNT_LOG("swept %u orphan mount(s)", swept);
}

void oa_barghest_mount_tick(X86Ctx *ctx, int playable)
{
    if (++poll_ticks >= 20u) {
        poll_ticks = 0;
        poll_control_files();
    }
    if (!playable) {
        dismount(ctx, "not_playable");
        orphan_sweep_done = 0;
        stuck_pose_checked = 0;
        return;
    }
    uint32_t player = local_player_actor();
    if (player && !orphan_sweep_done) {
        orphan_sweep_done = 1;
        sweep_orphan_mounts(ctx, player);
    }
    if (!player || !requested_kind) {
        dismount(ctx, !player ? "no_player" : "requested_off");
        if (player && !mount_actor && !stuck_pose_checked) {
            stuck_pose_checked = 1;
            reset_stuck_seated_pose(ctx, player);
        }
        return;
    }
    if (mount_actor && active_player == player && active_kind != requested_kind &&
        active_part(mount_actor, MOUNT_TRANSFORM_PART)) {
        /* Seamless mount swap: keep the rider seated and only swap the mount actor! */
        MOUNT_LOG("swap_mount %d -> %d old=%08x", active_kind, requested_kind, mount_actor);
        if (mount_anim_part && mount_anim_paused)
            st8(mount_anim_part + COMPONENT_FLAGS, (uint8_t)(ld8(mount_anim_part + COMPONENT_FLAGS) | COMPONENT_FLAG_ACTIVE));
        uint32_t mxf = active_part(mount_actor, MOUNT_TRANSFORM_PART);
        if (mxf) {
            warp_actor(ctx, mxf, 0.0f, 0.0f, -50000.0f);
            sync_render_matrix(ctx, mxf);
        }
        uint32_t mact = active_part(mount_actor, MOUNT_ACTOR_PART);
        if (mact) st8(mact + COMPONENT_FLAGS, (uint8_t)(ld8(mact + COMPONENT_FLAGS) & ~COMPONENT_FLAG_ACTIVE));
        uint32_t mren = active_part(mount_actor, MOUNT_RENDER_PART);
        if (mren) st8(mren + COMPONENT_FLAGS, (uint8_t)(ld8(mren + COMPONENT_FLAGS) & ~COMPONENT_FLAG_ACTIVE));
        destroy_pet(ctx, mount_actor);
        mount_actor = 0;
        mount_anim_part = 0;
        mount_anim_paused = 0;
        mount_motion = 0;
        mount_anim_handle = -1;
        mount_root_fab = 0;
        mount_pose_base = 0;
        mount_pose_count = 0;
        mount_saddle_bone = 0;
        mount_saddle_wait = 0;
        mount_has_centerline = 0;
        mount_spine_has_rest = 0;
        mount_bob_x = 0.0f;
        mount_bob_y = 0.0f;
        mount_bob_z = 0.0f;
        active_kind = 0;
    } else if (mount_actor && (active_player != player || active_kind != requested_kind ||
                               !active_part(mount_actor, MOUNT_TRANSFORM_PART))) {
        dismount(ctx, "respawn");
    }
    if (!mount_actor) {
        const MountPreset *mp = &kMountPresets[(requested_kind >= 1 && requested_kind <= 4) ? requested_kind : 2];
        uint32_t simtype = mp->simtype;
        mount_actor = spawn_pet_at_actor(ctx, simtype, player);
        if (!mount_actor && mp->fallback) {
            simtype = mp->fallback;
            mount_actor = spawn_pet_at_actor(ctx, simtype, player);
        }
        if (!mount_actor) {
            uint64_t now_fail = mount_now_ns();
            if (now_fail >= next_fail_log_ns) {
                MOUNT_LOG("spawn failed kind=%d simtype=%08x player=%08x", requested_kind, simtype, player);
                next_fail_log_ns = now_fail + 2000000000ull;
            }
            return;
        }
        active_player = player;
        active_kind = requested_kind;
        has_prev_pos = 0;
        /* Move the mount's Bullet collision capsule 50m underground, then disable
         * AI, Movement, and Physics so its capsule never collides with the player. */
        uint32_t player_xf0 = active_part(player, MOUNT_TRANSFORM_PART);
        uint32_t mount_xf0 = active_part(mount_actor, MOUNT_TRANSFORM_PART);
        if (player_xf0 && mount_xf0) {
            warp_actor(ctx, mount_xf0,
                       ldf(player_xf0 + MOUNT_TRANSFORM_POSITION),
                       ldf(player_xf0 + MOUNT_TRANSFORM_POSITION + MOUNT_VECTOR_Y),
                       ldf(player_xf0 + MOUNT_TRANSFORM_POSITION + MOUNT_VECTOR_Z) - 5000.0f);
        }
        uint32_t ai = active_part(mount_actor, MOUNT_AI_PART);
        if (ai) st8(ai + COMPONENT_FLAGS, (uint8_t)(ld8(ai + COMPONENT_FLAGS) & ~COMPONENT_FLAG_ACTIVE));
        uint32_t mv = active_part(mount_actor, MOUNT_MOVEMENT_PART);
        if (mv) st8(mv + COMPONENT_FLAGS, (uint8_t)(ld8(mv + COMPONENT_FLAGS) & ~COMPONENT_FLAG_ACTIVE));
        uint32_t ph = active_part(mount_actor, MOUNT_PHYSICS_PART);
        if (ph) {
            st16(ph + MOUNT_PHYSICS_FLAGS, (uint16_t)(ld16(ph + MOUNT_PHYSICS_FLAGS) | MOUNT_PHYSICS_SKIP_INTEGRATION));
            st8(ph + COMPONENT_FLAGS, (uint8_t)(ld8(ph + COMPONENT_FLAGS) & ~COMPONENT_FLAG_ACTIVE));
        }
        /* Disable Stats and Senses so the mount has no health bar/nameplate
         * and cannot be targeted by attacks while PartActor stays active to render. */
        uint32_t st = active_part(mount_actor, MOUNT_STATS_PART);
        if (st) st8(st + COMPONENT_FLAGS, (uint8_t)(ld8(st + COMPONENT_FLAGS) & ~COMPONENT_FLAG_ACTIVE));
        uint32_t sn = active_part(mount_actor, MOUNT_SENSES_PART);
        if (sn) st8(sn + COMPONENT_FLAGS, (uint8_t)(ld8(sn + COMPONENT_FLAGS) & ~COMPONENT_FLAG_ACTIVE));
        mount_anim_part = active_part(mount_actor, MOUNT_ANIMATION_PART);
        mount_anim_paused = 0;
        spawn_warmup_ticks = 6u;
        if (!ever_seated) {
            unseated_ticks = 0;
            sit_retry_count = 0;
            mount_spawn_ns = mount_now_ns();
            next_sit_retry_ns = mount_spawn_ns + 250000000ull;
        }
        MOUNT_LOG("mounted kind=%d simtype=%08x mount=%08x player=%08x ai=%d mv=%d ph=%d st=%d sn=%d",
                  active_kind, simtype, mount_actor, player, ai != 0, mv != 0, ph != 0, st != 0, sn != 0);
    }

    uint32_t player_xf = active_part(player, MOUNT_TRANSFORM_PART);
    uint32_t mount_xf = active_part(mount_actor, MOUNT_TRANSFORM_PART);
    if (!player_xf || !mount_xf) return;

    float x = ldf(player_xf + MOUNT_TRANSFORM_POSITION);
    float y = ldf(player_xf + MOUNT_TRANSFORM_POSITION + MOUNT_VECTOR_Y);
    float z = ldf(player_xf + MOUNT_TRANSFORM_POSITION + MOUNT_VECTOR_Z);

    float fx = ldf(player_xf + MOUNT_TRANSFORM_FORWARD_X);
    float fy = ldf(player_xf + MOUNT_TRANSFORM_FORWARD_Y);
    float flen = hypotf(fx, fy);
    float mx = x, my = y;
    if (flen > 0.01f && requested_fwd_offset != 0.0f) {
        mx += (fx / flen) * requested_fwd_offset;
        my += (fy / flen) * requested_fwd_offset;
    }

    /* Parabolic forward pounce-leap arc with crisp landing settle. */
    float jump_t = -1.0f;
    if (__atomic_load_n(&jump_active, __ATOMIC_RELAXED)) {
        uint64_t jnow = mount_now_ns();
        float elapsed = (jnow > jump_start_ns) ? (float)(jnow - jump_start_ns) * 1e-9f : 0.0f;
        const float jump_dur = 0.90f;
        const float settle_dur = 0.14f;
        const float jump_peak = 235.0f;
        if (elapsed >= jump_dur + settle_dur) {
            __atomic_store_n(&jump_active, 0, __ATOMIC_RELAXED);
            jump_z = 0.0f;
        } else if (elapsed < jump_dur) {
            jump_t = elapsed / jump_dur;
            /* C2-smooth parabolic arc with explosive launch and soft apex. */
            float arc = 4.0f * jump_t * (1.0f - jump_t);
            jump_z = jump_peak * arc * (1.15f - 0.15f * arc);
        } else {
            float st = (elapsed - jump_dur) / settle_dur;
            jump_t = 1.0f + st;
            jump_z = -10.0f * sinf(st * 3.14159265f);
        }
    } else {
        jump_z = 0.0f;
    }

    warp_actor(ctx, mount_xf, mx, my, z + (jump_z > 0.0f ? jump_z : 0.0f));
    copy_orientation(ctx, mount_xf, player_xf);
    if (requested_mount_scale != 1.0f) {
        stf(mount_xf + MOUNT_TRANSFORM_SCALE_X, requested_mount_scale);
        stf(mount_xf + MOUNT_TRANSFORM_SCALE_Y, requested_mount_scale);
        stf(mount_xf + MOUNT_TRANSFORM_SCALE_Z, requested_mount_scale);
        sync_render_matrix(ctx, mount_xf);
    }

    /* Activate the f_00F3BCF0 render-matrix Z-lift hook for the player's
     * TransformPart and refresh her render matrix + Fab pose cache. */
    __atomic_store_n(&active_player_xf, player_xf, __ATOMIC_RELAXED);
    refresh_player_fabs(player);
    refresh_mount_bob(mount_actor);
    sync_render_matrix(ctx, player_xf);

    uint64_t now = mount_now_ns();
    static uint64_t last_tick_ns;
    float tick_dt = (last_tick_ns && now > last_tick_ns)
                    ? (float)(now - last_tick_ns) * 1e-9f : 0.016f;
    if (tick_dt < 0.001f) tick_dt = 0.001f;
    if (tick_dt > 0.05f) tick_dt = 0.05f;
    last_tick_ns = now;
    if (mount_spine_has_rest && mount_saddle_bone < mount_pose_count)
        sample_mount_saddle_live(tick_dt);

    if (!has_prev_pos) {
        prev_x = x;
        prev_y = y;
        prev_ns = now;
        has_prev_pos = 1;
    } else if (now > prev_ns) {
        float dt = (float)(now - prev_ns) * 1e-9f;
        /* Sample over >= 20 ms so 120Hz render ticks between physics steps
         * never report false 0-displacement spikes while keeping stop latency low. */
        if (dt >= 0.020f) {
            float dx = x - prev_x;
            float dy = y - prev_y;
            float inst = (dt < 0.5f) ? (hypotf(dx, dy) / dt) : 0.0f;
            last_inst_speed = inst;
            if (inst <= 45.0f) {
                fast_speed = 0.0f;
            } else {
                fast_speed += (inst - fast_speed) * (1.0f - expf(-28.0f * dt));
            }
            float spd_rate = (inst < 30.0f) ? 18.0f : 12.0f;
            smooth_speed += (inst - smooth_speed) * (1.0f - expf(-spd_rate * dt));
            if (smooth_speed < 2.0f) smooth_speed = 0.0f;
            prev_x = x;
            prev_y = y;
            prev_ns = now;
        }
    }
    int input_seen = __atomic_load_n(&move_input_seen, __ATOMIC_RELAXED);
    int input_lvl = __atomic_load_n(&move_input_level, __ATOMIC_RELAXED);
    int input_stopped = (input_seen && input_lvl == 0);
    if (input_stopped && fast_speed > 0.0f)
        fast_speed = 0.0f;
    float speed = input_stopped ? 0.0f : smooth_speed;

    /* Continuous dt-normalized riding lean (no discrete stair-steps). */
    float target_lean = 0.0f;
    if (jump_t >= 0.0f && jump_t < 1.0f) {
        if (jump_t < 0.28f)      target_lean = 8.0f;
        else if (jump_t < 0.65f) target_lean = requested_lean_deg + 4.0f;
        else                     target_lean = requested_lean_deg + 14.0f;
    } else if (jump_t >= 1.0f) {
        target_lean = 18.0f;
    } else if (speed > 20.0f) {
        float frac = (speed - 20.0f) / 300.0f;
        if (frac > 1.0f) frac = 1.0f;
        target_lean = frac * requested_lean_deg;
    }
    current_lean_deg += (target_lean - current_lean_deg) * (1.0f - expf(-10.0f * tick_dt));

    if (spawn_warmup_ticks > 0u) {
        --spawn_warmup_ticks;
    } else if (active_kind >= 1 && active_kind <= 4) {
        const MountPreset *mp = &kMountPresets[active_kind];
        uint32_t want_mount_motion = mount_motion ? mount_motion : mp->idle_motion;
        if (jump_t >= 0.0f && jump_t < 1.0f) {
            want_mount_motion = mp->jump_motion ? mp->jump_motion : mp->run_motion;
        } else if (mount_motion == mp->run_motion) {
            /* Begin Run -> Idle cross-fade immediately on stick release or sharp
             * deceleration (< 140 cm/s) so the gallop finishes as the mount halts
             * instead of running in place while stationary. */
            if (input_stopped || last_inst_speed < 140.0f || fast_speed <= 60.0f)
                want_mount_motion = mp->idle_motion;
            else
                want_mount_motion = mp->run_motion;
        } else if (mount_motion == mp->idle_motion) {
            if (!input_stopped && ((input_seen && input_lvl >= 2 && fast_speed > 40.0f) || fast_speed > 190.0f))
                want_mount_motion = mp->run_motion;
            else if (!input_stopped && fast_speed > 40.0f)
                want_mount_motion = mp->walk_motion;
            else
                want_mount_motion = mp->idle_motion;
        } else {
            if (input_stopped || fast_speed <= 35.0f)
                want_mount_motion = mp->idle_motion;
            else if ((input_seen && input_lvl >= 2 && fast_speed > 80.0f) || fast_speed > 210.0f)
                want_mount_motion = mp->run_motion;
            else
                want_mount_motion = mp->walk_motion;
        }
        set_looped_clip(ctx, mount_actor, want_mount_motion,
                        &mount_motion, &mount_anim_handle);
        if (mount_anim_handle < 0 && want_mount_motion != mp->run_motion) {
            set_looped_clip(ctx, mount_actor, mp->run_motion,
                            &mount_motion, &mount_anim_handle);
        }
    }

    uint32_t eff_speed = (jump_t >= 0.0f && jump_t < 1.0f)
                         ? (requested_speed_pct + 180u) : requested_speed_pct;
    set_speed_percentage(ctx, player, eff_speed);
    if (requested_sit && !ever_seated && !player_is_seated() &&
        sit_retry_count < 4u && next_sit_retry_ns && now >= next_sit_retry_ns) {
        /* Post-load animation state can drop the first secondary clip before
         * PartAnimation settles; retry applying the seated clip automatically. */
        rider_motion = 0;
        ++sit_retry_count;
        next_sit_retry_ns = now + 250000000ull;
        MOUNT_LOG("retry rider seat clip (%u)", sit_retry_count);
    }
    set_looped_clip(ctx, player, requested_sit ? requested_rider_motion : 0,
                    &rider_motion, &rider_anim_handle);

    /* Auto-dismount cleanly if combat/dodge/spell cancels the seated clip.
     * Wait until the rider has actually seated first (with a 2.5s spawn grace
     * window) and require 12 consecutive unseated ticks so mount swaps never
     * falsely vanish during the initial animation blend-in. */
    if (requested_sit) {
        if (player_is_seated()) {
            ever_seated = 1;
            unseated_ticks = 0;
        } else if ((ever_seated && ++unseated_ticks >= 12u) ||
                   (!ever_seated && mount_spawn_ns && now > mount_spawn_ns + 2500000000ull)) {
            dismount(ctx, "combat_or_clip_ended");
            requested_kind = 0;
            const char *root = getenv("OA_OFFLINE_ROOT");
            if (root) {
                char path[2048];
                if (snprintf(path, sizeof path, "%s/barghest-mount", root) < (int)sizeof path)
                    remove(path);
            }
        }
    }
}
