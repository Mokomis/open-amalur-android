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

extern void f_00AA0850(X86Ctx *); /* global script/game service singleton */
extern void f_00E45C60(X86Ctx *); /* spawn actor at ref actor location (stdcall) */
extern void f_00E42520(X86Ctx *); /* destroy_actor (thiscall) */
extern void f_00E3AFC0(X86Ctx *); /* set_facing (thiscall) */
extern void f_00E3CE60(X86Ctx *); /* start_secondary_anim_looped */
extern void f_00F34EC0(X86Ctx *); /* PartAnimation::remove_anim (thiscall) */
extern void f_00F5DD50(X86Ctx *); /* TransformPart::set_position (thiscall) */

/* Verified from patch_0.pak symtables 153539496 (simtypes) and 117826706 (motions). */
enum {
    SIMTYPE_BARGHEST_PET = 0x001ecae0u, /* dlc1_barghest_feral_pet */
    SIMTYPE_WOLF_PET     = 0x001fd266u, /* dlc1_wolf_pet */
    SIMTYPE_BEAR_PET     = 0x001dadf0u, /* dlc1_bear_pet */

    MOTION_BARGHEST_IDLE = 0x0008998cu, /* Barghest_idle_01 */
    MOTION_BARGHEST_WALK = 0x00187c9du, /* Barghest_Walk */
    MOTION_BARGHEST_RUN  = 0x001aae9bu, /* Barghest_Run */

    MOTION_PLAYER_SIT_M  = 0x001ec97eu, /* DLC1_Player_Sit_In_Throne_Idle */
    MOTION_PLAYER_SIT_F  = 0x001ec983u  /* DLC1_Player_Sit_In_Throne_Idle_F */
};

static uint32_t active_player;
static uint32_t mount_actor;
static int active_kind;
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

static uint32_t script_service(X86Ctx *ctx)
{
    X86Ctx saved = *ctx;
    ctx->esp = (ctx->esp - 64u) & ~15u;
    st32(ctx->esp, 0);
    f_00AA0850(ctx);
    uint32_t svc = ctx->eax;
    *ctx = saved;
    return svc;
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
    uint32_t svc = script_service(ctx);
    if (!svc) return;
    X86Ctx saved = *ctx;
    uint32_t stack = (ctx->esp - 128u) & ~15u;
    uint32_t out_ptr = stack + 48u;
    st32(out_ptr, 0);
    st32(stack, 0);
    st32(stack + 4u, out_ptr);
    st32(stack + 8u, actor);
    ctx->ecx = svc;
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

static void face_actor(X86Ctx *ctx, uint32_t actor, float radians)
{
    uint32_t svc = script_service(ctx);
    if (!svc) return;
    X86Ctx saved = *ctx;
    uint32_t stack = (ctx->esp - 128u) & ~15u;
    st32(stack, 0);
    st32(stack + 4u, actor);
    stf(stack + 8u, radians);
    ctx->ecx = svc;
    ctx->esp = stack;
    f_00E3AFC0(ctx);
    *ctx = saved;
}

static void set_looped_clip(X86Ctx *ctx, uint32_t actor, uint32_t motion,
                            uint32_t *cur_motion, int32_t *cur_handle)
{
    if (*cur_motion == motion && (*cur_handle >= 0 || motion == 0))
        return;
    X86Ctx saved = *ctx;
    uint32_t stack = (ctx->esp - 128u) & ~15u;
    if (*cur_handle >= 0) {
        uint32_t anim = active_part(actor, MOUNT_ANIMATION_PART);
        if (anim) {
            ctx->ecx = anim;
            ctx->esp = stack;
            st32(stack, 0);
            st32(stack + 4u, (uint32_t)*cur_handle);
            f_00F34EC0(ctx);
            *ctx = saved;
        }
    }
    *cur_motion = motion;
    *cur_handle = -1;
    if (motion && actor) {
        ctx->esp = stack;
        st32(stack, 0);
        st32(stack + 4u, actor);
        st32(stack + 8u, stack + 16u);
        st32(stack + 16u, motion);
        f_00E3CE60(ctx);
        *cur_handle = (int32_t)ctx->eax;
        *ctx = saved;
    }
}

static void dismount(X86Ctx *ctx, const char *reason)
{
    if (!mount_actor && rider_anim_handle < 0) return;
    MOUNT_LOG("dismount reason=%s mount=%08x player=%08x", reason, mount_actor, active_player);
    if (active_player)
        set_looped_clip(ctx, active_player, 0, &rider_motion, &rider_anim_handle);
    if (mount_actor) {
        set_looped_clip(ctx, mount_actor, 0, &mount_motion, &mount_anim_handle);
        destroy_pet(ctx, mount_actor);
    }
    mount_actor = 0;
    active_player = 0;
    active_kind = 0;
    mount_motion = 0;
    mount_anim_handle = -1;
    rider_motion = 0;
    rider_anim_handle = -1;
    has_prev_pos = 0;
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
        requested_kind = (ch >= '1' && ch <= '3') ? (ch - '0') : 0;
    }
    if (snprintf(path, sizeof path, "%s/barghest-mount-sit", root) < (int)sizeof path) {
        FILE *f = fopen(path, "r");
        int ch = f ? fgetc(f) : EOF;
        if (f) fclose(f);
        requested_sit = (ch == '0') ? 0 : 1;
    }
}

static uint32_t simtype_for_kind(int kind)
{
    if (kind == 2) return SIMTYPE_WOLF_PET;
    if (kind == 3) return SIMTYPE_BEAR_PET;
    return SIMTYPE_BARGHEST_PET;
}

void oa_barghest_mount_tick(X86Ctx *ctx, int playable)
{
    if (++poll_ticks >= 15u) {
        poll_ticks = 0;
        poll_control_files();
    }
    if (!playable) {
        dismount(ctx, "not_playable");
        return;
    }
    uint32_t player = local_player_actor();
    if (!player || !requested_kind) {
        dismount(ctx, !player ? "no_player" : "requested_off");
        return;
    }
    if (mount_actor && (active_player != player || active_kind != requested_kind ||
                        !active_part(mount_actor, MOUNT_TRANSFORM_PART))) {
        dismount(ctx, "respawn");
    }
    if (!mount_actor) {
        uint32_t simtype = simtype_for_kind(requested_kind);
        mount_actor = spawn_pet_at_actor(ctx, simtype, player);
        if (!mount_actor) {
            MOUNT_LOG("spawn failed simtype=%08x player=%08x", simtype, player);
            return;
        }
        active_player = player;
        active_kind = requested_kind;
        has_prev_pos = 0;
        /* Disable AI component so the mount acts purely as a player-driven puppet. */
        uint32_t ai = active_part(mount_actor, MOUNT_AI_PART);
        if (ai) st8(ai + COMPONENT_FLAGS, (uint8_t)(ld8(ai + COMPONENT_FLAGS) & ~COMPONENT_FLAG_ACTIVE));
        MOUNT_LOG("mounted kind=%d simtype=%08x mount=%08x player=%08x ai_disabled=%d",
                  active_kind, simtype, mount_actor, player, ai != 0);
    }

    uint32_t player_xf = active_part(player, MOUNT_TRANSFORM_PART);
    uint32_t mount_xf = active_part(mount_actor, MOUNT_TRANSFORM_PART);
    if (!player_xf || !mount_xf) return;

    float x = ldf(player_xf + MOUNT_TRANSFORM_POSITION);
    float y = ldf(player_xf + MOUNT_TRANSFORM_POSITION + MOUNT_VECTOR_Y);
    float z = ldf(player_xf + MOUNT_TRANSFORM_POSITION + MOUNT_VECTOR_Z);

    warp_actor(ctx, mount_xf, x, y, z);

    uint64_t now = mount_now_ns();
    float speed = 0.0f;
    if (has_prev_pos && now > prev_ns) {
        float dt = (float)(now - prev_ns) * 1e-9f;
        float dx = x - prev_x;
        float dy = y - prev_y;
        float dist = hypotf(dx, dy);
        if (dt > 0.001f && dt < 0.5f) speed = dist / dt;
        if (dist > 1.0f) face_actor(ctx, mount_actor, atan2f(dy, dx));
    }
    prev_x = x;
    prev_y = y;
    prev_ns = now;
    has_prev_pos = 1;

    if (active_kind == 1) {
        uint32_t want_motion = speed > 240.0f ? MOTION_BARGHEST_RUN
                             : speed > 25.0f  ? MOTION_BARGHEST_WALK
                                              : MOTION_BARGHEST_IDLE;
        set_looped_clip(ctx, mount_actor, want_motion, &mount_motion, &mount_anim_handle);
    }

    if (requested_sit) {
        uint32_t profile = active_part(player, MOUNT_PROFILE_PART);
        int female = profile && ld32(profile + PROFILE_BODY_VARIANT) != 0;
        set_looped_clip(ctx, player, female ? MOTION_PLAYER_SIT_F : MOTION_PLAYER_SIT_M,
                        &rider_motion, &rider_anim_handle);
    } else {
        set_looped_clip(ctx, player, 0, &rider_motion, &rider_anim_handle);
    }
}
