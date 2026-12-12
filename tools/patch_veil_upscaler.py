"""Add Upscaler selection to Options -> Resolution and center Back/Select button labels."""

from struct import iter_unpack, pack, unpack_from

from amalur_script import parse_bytes
from fit_veil_panels import Layout, TOP
from mark_veil_portraits import Code, constant_value, insert
from patch_veil_environment import repack_script

UPSCALER_KEY = "VeilUpscalerMode"
UPSCALER_LABELS = "m_veil_upscaler_labels"
UPSCALER_CHOICES = ("Hardware", "SGSR v1", "FSR 1.0", "SGSR v2", "NPU (QNN)")
SCALE_3D_KEY = "Veil3DScale"
SCALE_3D_LABELS = "m_veil_3d_scale_labels"
SCALE_3D_CHOICES = ("100%", "83%", "67%", "50%")
ROSE_LABEL_TOP = 5


def append_upscaler_callbacks(data):
    parsed = parse_bytes(data)
    children = parsed["chunk"]["root_function"]["children"]
    first = children[0]["file_offset"] - 4
    end = children[-1]["end_file_offset"]

    def constant(text):
        raw = text.encode("ascii") + b"\0"
        return pack(">I", len(raw)) + raw

    callbacks = []
    for key, labels in ((UPSCALER_KEY, UPSCALER_LABELS), (SCALE_3D_KEY, SCALE_3D_LABELS)):
        for child in children[183:185]:
            original = data[child["file_offset"]:child["end_file_offset"]]
            if original.count(constant("VeilRenderResolution")) != 1:
                raise ValueError("Unrecognized resolution callback")
            callback = original.replace(constant("VeilRenderResolution"), constant(key))
            callbacks.append(callback.replace(constant("m_veil_resolution_labels"), constant(labels)))
    result = data[:first] + pack(">I", len(children) + len(callbacks)) + data[first + 4:end]
    result += b"".join(callbacks) + data[end:]
    base_idx = len(children)
    return repack_script(data, parsed, result), base_idx, base_idx + 2


def patch_options(data):
    parsed = parse_bytes(data)
    root = parsed["chunk"]["root_function"]
    constants = [constant_value(c) for c in root["constants"]]
    if UPSCALER_KEY in constants or SCALE_3D_KEY in constants:
        raise ValueError("Upscaler or 3D scale option is already installed")
    if not {"Graphics", "Resolution", "m_options_list", "veil_native_hardware_scaling"}.issubset(
        value for value in constants if isinstance(value, str)
    ):
        raise ValueError("Expected the Veil Resolution and Graphics menus")
    if root["instructions"][-1]["opcode_name"] != "RETURN":
        raise ValueError("Unrecognized Veil options initialization")

    data, upscaler_getter, scale_3d_getter = append_upscaler_callbacks(data)
    parsed = parse_bytes(data)
    root = parsed["chunk"]["root_function"]
    base = root["maximum_stack_size"]
    call, section, row, value, field, second, third, fourth, fifth = range(base, base + 9)

    code = Code(root)

    def set_row(name, literal=None):
        if literal is not None:
            code.load(value, literal)
        code.load(field, name)
        code.op("SETTABLE_S", row, field, value)

    def emit_choice_row(key, display, labels_global, choices, getter_idx):
        slots = (field, second, third, fourth, fifth)[:len(choices)]
        assert len(choices) == len(slots)
        code.op("NEWTABLE", value, len(choices), 0)
        for reg, choice in zip(slots, choices):
            code.load(reg, choice)
        code.op("SETLIST", value, len(choices), 1)
        code.wide("SETGLOBAL", value, code.index(labels_global))

        code.glob(call, "table")
        code.load(row, "insert")
        code.op("GETTABLE_S", call, call, row)
        code.op("DATA")
        code.op("DATA")
        code.glob(section, "m_options_list")
        code.field(section, section, "Resolution")
        code.op("NEWTABLE", row, 0, 8)
        set_row("id", key)
        set_row("display", display)
        set_row("default", 1)
        code.wide("CLOSURE", value, getter_idx)
        set_row("get")
        code.wide("CLOSURE", value, getter_idx + 1)
        set_row("callback")

        code.op("NEWTABLE", value, len(choices), 0)
        for idx, reg in enumerate(slots):
            code.load(reg, idx)
        code.op("SETLIST", value, len(choices), 1)
        set_row("params")

        code.op("NEWTABLE", value, len(choices), 0)
        for reg, choice in zip(slots, choices):
            code.load(reg, choice)
        code.op("SETLIST", value, len(choices), 1)
        set_row("display_vals")

        code.op("NEWTABLE", value, 0, 2)
        code.op("LOADBOOL", field, 1, 0)
        for menu in ("main", "ledger"):
            code.load(second, menu)
            code.op("SETTABLE_S", value, second, field)
        set_row("menu_type")

        code.op("CALL_I", call, 3, 1)

    emit_choice_row(UPSCALER_KEY, "Upscaler", UPSCALER_LABELS, UPSCALER_CHOICES, upscaler_getter)
    emit_choice_row(SCALE_3D_KEY, "3D Render Scale", SCALE_3D_LABELS, SCALE_3D_CHOICES, scale_3d_getter)

    start, end, replacement = insert(data, root, len(root["instructions"]) - 1, code, base + 9)
    result = repack_script(data, parsed, data[:start] + replacement + data[end:])
    parse_bytes(result)
    return result


def patch_batch(data):
    count, = unpack_from("<I", data)
    offset = 4 + count * 8
    directory, scripts = [], []
    found = False
    for key, size in iter_unpack("<II", data[4:offset]):
        script = data[offset:offset + size]
        offset += size
        if key == 13523:
            script = patch_options(script)
            found = True
        directory.append(pack("<II", key, len(script)))
        scripts.append(script)
    if not found or offset != len(data):
        raise ValueError("Missing or incomplete Veil Graphics menu")
    return data[:4] + b"".join(directory) + b"".join(scripts)


def patch_button_rose(data):
    layout = Layout(data)
    updated = 0
    for node in (149, 157, 165, 175):
        fields = {
            layout.symbols[w & 4095]: layout.values[(w >> 12) & 4095]
            for w in layout.attributes[node]
        }
        if fields.get(3971938) != b"button_label" or fields.get(TOP) != b"0":
            raise ValueError(f"Unexpected button_rose label node {node}: {fields}")
        layout.set(node, {TOP: ROSE_LABEL_TOP})
        updated += 1
    if updated != 4:
        raise ValueError("Missing button_rose label nodes")
    return layout.encode()
