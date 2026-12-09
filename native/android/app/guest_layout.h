#ifndef GUEST_LAYOUT_H
#define GUEST_LAYOUT_H
/* Layouts of the retail game's (x86, koa.exe cs:15032) data structures that
 * hand-written hooks read through ld8/ld32/st32 on guest addresses.
 *
 * Rules (see CLAUDE.md):
 *   - Hand-written code never uses a raw offset into a game structure; add the
 *     field here and use the name.
 *   - Each structure and field is defined once, in this file.
 *   - Name a field from what the engine provably does with it. If its meaning
 *     is not established, call it UNKNOWN_<offset> and say what is known.
 *
 * Offsets are relative to the start of the structure. Guest pointers are
 * 32-bit addresses in the emulated address space, so these are offsets, not
 * C structs. */

/* Global pointers in koa.exe's data section. */
enum {
    GUEST_ENTITY_MANAGER_PTR = 0x19fec38, /* entity manager: owns the entity pool */
    GUEST_RENDER_MANAGER_PTR = 0x19fdf54, /* render/fab manager: model references, fab lookup */
    GUEST_GAME_DATA_PTR      = 0x19fe9c4, /* game data: owns the equipment type table */
};

/* Entity manager (*GUEST_ENTITY_MANAGER_PTR). */
enum {
    ENTITY_MANAGER_POOL = 0x2238, /* embedded entity pool */
};

/* Entity ids: the low 16 bits index the entity pool; ids with no bits set in
 * ENTITY_ID_SERIAL_MASK are not valid entities. */
enum {
    ENTITY_ID_INDEX_MASK  = 0x0000ffff,
    ENTITY_ID_SERIAL_MASK = 0x0fff0000,
    ENTITY_ID_MASK        = 0x0fffffff,
};

/* Entity pool, embedded in the entity manager. An entity id's low 16 bits
 * index the tables; the slot is live only if the stored id matches. */
enum {
    ENTITY_POOL_ENTITIES = 0x0c, /* pointer to an array of entity pointers */
    ENTITY_POOL_IDS      = 0x1c, /* pointer to an array of entity ids */
    ENTITY_POOL_COUNT    = 0x20, /* number of slots */
};

/* Entity. */
enum {
    ENTITY_COMPONENTS = 0x3c,  /* array of component pointers, indexed by component type */
    ENTITY_FLAGS      = 0x10c, /* byte; ENTITY_FLAG_ACTIVE */
};
enum { ENTITY_FLAG_ACTIVE = 0x01 };

/* Header shared by every component. */
enum {
    COMPONENT_OWNER = 0x18, /* id of the entity that owns this component */
    COMPONENT_FLAGS = 0x20, /* byte; COMPONENT_FLAG_ACTIVE */
};
enum { COMPONENT_FLAG_ACTIVE = 0x01 };

/* Player object (returned by f_00DBAC90). */
enum {
    PLAYER_INPUT_STACK = 0x18,
    PLAYER_LOCAL_SLOT = 0x100,
    PLAYER_ACTOR = 0x1ec, /* entity id of the player's actor */
};

/* Equipment component (component type 9). */
enum {
    EQUIPMENT_SLOT_TABLE = 0x34, /* pointer to an array of equipped item ids, one per slot */
    EQUIPMENT_SLOT_COUNT = 0x38,
};

/* Item component (component type 10). */
enum {
    ITEM_EQUIP_TYPE = 0x74, /* equipment type; selects the slot group in the type table */
    ITEM_OWNER      = 0x8c, /* entity id of the actor holding the item */
};

/* Weapon component (component type 11). */
enum {
    WEAPON_CLASS = 0x1f0, /* compared against the original class table by ACTOR.is_weapon_class */
};

/* Character profile component (component type 8). */
enum {
    PROFILE_BODY_VARIANT = 0x28, /* nonzero selects RENDER_BODY_MODEL_1 for fitted armor */
};

/* Rendering component (component type 7). Hooks copy RENDER_COMPONENT_SIZE
 * bytes to build a substitute view on the guest stack. */
enum {
    RENDER_PRIMARY_MODEL   = 0x28, /* model for weapons; used for rigid items when >= 2 */
    RENDER_BODY_MODEL_0    = 0x2c, /* fitted armor model when PROFILE_BODY_VARIANT is 0 */
    RENDER_BODY_MODEL_1    = 0x30, /* fitted armor model when PROFILE_BODY_VARIANT is nonzero */
    RENDER_SECONDARY_MODEL = 0x34, /* shield model; rigid fallback when the primary is < 2 */
    RENDER_UNKNOWN_3C      = 0x3c, /* kept from the equipped item when swapping appearance */
    RENDER_UNKNOWN_40      = 0x40, /* kept from the equipped item when swapping appearance */
    RENDER_COMPONENT_SIZE  = 0x44,
};

/* Game data (*GUEST_GAME_DATA_PTR). */
enum {
    GAME_DATA_EQUIP_TYPES = 0x2ee4, /* equipment type table (f_00DD0650 first slot, f_00DD0670 size) */
};

/* Fab (scene node) returned by the render manager's fab lookup (f_00C8AD60). */
enum {
    FAB_CHILDREN    = 0x24,  /* pointer to an array of child fab handles */
    FAB_CHILD_COUNT = 0x28,
    FAB_MODEL       = 0x198, /* model mounted on this node */
    FAB_FLAGS       = 0x1d0,
};
enum { FAB_FLAG_UNKNOWN_2000 = 0x2000 /* preserved when a mount is replaced */ };

/* Character portrait window (the inventory/equipment paper doll). */
enum {
    PORTRAIT_WINDOW_VIEW  = 0x410, /* portrait object passed to the refresh calls */
    PORTRAIT_WINDOW_FAB   = 0x470, /* handle of the portrait's root fab; >= 2 when valid */
    PORTRAIT_WINDOW_SCENE = 0x928, /* scene used when creating a replacement mount */
};


/* cs:15032 input binding resources. The original input matcher f_00B97900
 * publishes UI events. Flag 4 also publishes the matched action handles to
 * the player animation graph through f_00B8A350. */
enum {
    SPELL_SYSTEM_MANAGER = 0x19fd5e4,
    SPELL_ACTION_MANAGER = 0x19f4d94,
    SPELL_SEQUENCE_MANAGER = 0x19f4d90,
    SPELL_ACTION_MANAGER_VTABLE = 0x173607c,
    SPELL_SEQUENCE_MANAGER_VTABLE = 0x17342ac,
    SPELL_ACTION_VTABLE = 0x1736458,
    SPELL_ASSET_COUNT = 0x5c,
    SPELL_ASSET_FLAGS = 0x28,
    SPELL_ASSET_LOADED = 4,
    SPELL_ASSET_INVALID = 16,
    SPELL_ACTION_EVENTS = 0x0c,
    SPELL_ACTION_EVENT_COUNT = 0x10,
    SPELL_ACTION_BINDINGS = 0x1c,
    SPELL_ACTION_BINDING_COUNT = 0x20,
    SPELL_ACTION_FLAGS = 0x2c,
    SPELL_PUBLISH_TO_ACTOR = 4,
    SPELL_EVENT_RECORD_SIZE = 0x18,
    SPELL_EVENT_PRIMARY_STRINGS = 0,
    SPELL_EVENT_STRING_COUNT = 4,
    SPELL_EVENT_INSTANCE = 0x14,
    SPELL_INPUT_STACK_VTABLE = 0x17369a4,
    SPELL_BROADCASTER = 0x44,
    SPELL_BROADCAST_LISTENERS = 4,
    SPELL_BROADCAST_COUNT = 8,
    SPELL_SEQUENCE_MATCHED_BINDING = 0x10,
    SPELL_MODE_EVENT_VTABLE = 0x1735a84,
    SPELL_MODE_EVENT_CONSUMED = 4,
    SPELL_MODE_EVENT_DATA = 8,
    SPELL_MODE_EVENT_COUNT = 12,
    SPELL_MODE_EVENT_CAPACITY = 16,
    SPELL_MODE_EVENT_ALLOCATOR = 20,
    SPELL_MODE_EVENT_GROWTH = 22,
    SPELL_SEQUENCE_VTABLE = 0x1736440,
    SPELL_SEQUENCE_CHORD_COUNT = 4,
    SPELL_SEQUENCE_CHORDS = 8,
    SPELL_SEQUENCE_HOLD_MILLISECONDS = 0x14,
    SPELL_CHORD_CONDITION_COUNT = 0,
    SPELL_CHORD_CONDITIONS = 4,
    SPELL_CONDITION_TIMED_HOLD = 4
};

/* f_BB39A0 matches an input-mode action before UI and actor publication.
 * f_ECBCD0 dispatches the selected row registered by f_ED6AA0. */
enum {
    INPUT_MODE_ACTION_HANDLES = 8,
    INPUT_MATCH_SEQUENCES = 0,
    INPUT_MATCH_INDICES = 0x10,
    INPUT_MATCH_STATE_SIZE = 0x14,
    INPUT_INTERACT_ACTION_HASH = 0x021f035c, /* interact_with_or_action */
    INTERACTION_QUEUE_ROWS = 0x3c74,
    INTERACTION_QUEUE_COUNT = 0x3c78,
    INTERACTION_QUEUE_SELECTED = 0x3c88,
    INTERACTION_ROW_SIZE = 0x20,
    INTERACTION_ROW_LABEL = 0x14,
    INTERACTION_ROW_ACTION = 0x1c,
    INTERACTION_JUMP_DOWN_LABEL = 0x00e21530, /* JUMP_DOWN_INTERACT */
    INTERACTION_JUMP_DOWN_ACTION = 0x00e50920 /* Locomotion_Jump_Down */
};

/* Actor/component layout for movement, animation, and mount prototyping
 * (cs:15032, f_00DBAC90, f_00F5DD50, f_00E3CE60, f_00F34EC0). */
enum {
    MOUNT_PLAYER_MANAGER = SPELL_SYSTEM_MANAGER,
    MOUNT_PLAYER_LIST = 0x164c,
    MOUNT_PLAYER_LIST_ENTRIES = 0x04,
    MOUNT_PLAYER_LIST_COUNT = 0x08,
    MOUNT_ACTOR_PART = 0,
    MOUNT_STATS_PART = 1,
    MOUNT_AI_PART = 2,
    MOUNT_MOTION_PART = 3,
    MOUNT_ANIMATION_PART = 4,
    MOUNT_MOTION_SPEED_SCALE = 0x34,
    MOUNT_TRANSFORM_PART = 6,
    MOUNT_RENDER_PART = 7,
    MOUNT_PROFILE_PART = 8,
    MOUNT_PHYSICS_PART = 15,
    MOUNT_SENSES_PART = 16,
    MOUNT_MOVEMENT_PART = 42,
    MOUNT_RENDER_FAB_HANDLE = 0x9c,
    MOUNT_RENDER_MGR_PTR = 0x19fdf54,
    MOUNT_RENDER_MGR_FABS = 0xc4,
    MOUNT_RENDER_MGR_FAB_COUNT = 0xc8,
    MOUNT_FAB_POSE_PTR = 0x34,
    MOUNT_FAB_POSE_COUNT = 0x38,
    MOUNT_FAB_ANIM_CTRL = 0x44,     /* AnimController inside Fab (koa.exe f356d2) */
    MOUNT_FAB_ATTACH_BONE = 0x150,  /* Parent skeleton bone index for attached child Fab */
    MOUNT_ANIM_CLIPS_PTR = 0x28,    /* AnimClipInstance** array (koa.exe c8f2f0) */
    MOUNT_ANIM_CLIPS_COUNT = 0x2c,  /* AnimClipInstance count (koa.exe c8f300) */
    MOUNT_CLIP_SPEED_A = 0x74,      /* AnimClipInstance base speed (koa.exe cb31d6) */
    MOUNT_CLIP_SPEED_B = 0x78,      /* AnimClipInstance speed mult (koa.exe cb31db) */
    MOUNT_BONE_STRIDE = 0x30,
    MOUNT_BONE_POS = 0x00,
    MOUNT_BONE_QUAT = 0x10,
    MOUNT_BONE_FLAGS = 0x2c,
    MOUNT_TRANSFORM_POSITION = 0x24,
    MOUNT_TRANSFORM_SCALE_X = 0x44,
    MOUNT_TRANSFORM_SCALE_Y = 0x48,
    MOUNT_TRANSFORM_SCALE_Z = 0x4c,
    MOUNT_TRANSFORM_SCALE = 0x94,
    MOUNT_TRANSFORM_FORWARD_X = 0x98,
    MOUNT_TRANSFORM_FORWARD_Y = 0x9c,
    MOUNT_TRANSFORM_ORIENTATION = 0xb0,
    MOUNT_PHYSICS_FLAGS = 0x344,
    MOUNT_PHYSICS_SKIP_INTEGRATION = 0x02,
    MOUNT_VECTOR_Y = 4,
    MOUNT_VECTOR_Z = 8
};

#endif
