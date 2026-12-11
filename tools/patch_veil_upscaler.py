"""Add Upscaler selection to Options -> Resolution and center Back/Select button labels."""

from struct import iter_unpack, pack, unpack_from

from amalur_script import parse_bytes
from fit_veil_inventory import insert_callback
from fit_veil_panels import Layout, TOP
from mark_veil_portraits import Code, constant_value, insert
from patch_veil_environment import repack_script

UPSCALER_KEY = "VeilUpscalerMode"
UPSCALER_LABELS = "m_veil_upscaler_labels"
UPSCALER_CHOICES = ("Hardware", "SGSR v1", "FSR 1.0")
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
    for child in children[183:185]:
        original = data[child["file_offset"]:child["end_file_offset"]]
        if original.count(constant("VeilRenderResolution")) != 1:
            raise ValueError("Unrecognized resolution callback")
        callback = original.replace(constant("VeilRenderResolution"), constant(UPSCALER_KEY))
        callbacks.append(callback.replace(constant("m_veil_resolution_labels"), constant(UPSCALER_LABELS)))
    result = data[:first] + pack(">I", len(children) + len(callbacks)) + data[first + 4:end]
    result += b"".join(callbacks) + data[end:]
    return repack_script(data, parsed, result), len(children)


def patch_named_template(data, root):
    template = root["children"][112]
    constants = [constant_value(c) for c in template["constants"]]
    if UPSCALER_KEY in constants:
        return data
    ops = template["instructions"]
    site, = (
        op["pc"]
        for op in ops
        if op["opcode_name"] == "EQ" and op["C_raw"] == 256 + constants.index("antialiasing")
    )
    if ops[site]["A"] != 1 or ops[site + 1]["opcode_name"] != "JMP":
        raise ValueError("Unrecognized Graphics named-choice selector")

    def select_upscaler(fn):
        code = Code(fn)
        code.op("EQ", 1, ops[site]["B_raw"], 256 + code.index(UPSCALER_KEY))
        # Jump past antialiasing's EQ, JMP +1, and fallback JMP +16 into the multi-choice branch.
        code.wide("JMP", 0, 65535 + 3)
        return code, fn["maximum_stack_size"]

    return insert_callback(data, 112, site, select_upscaler)


def patch_options(data):
    parsed = parse_bytes(data)
    root = parsed["chunk"]["root_function"]
    constants = [constant_value(c) for c in root["constants"]]
    if UPSCALER_KEY in constants:
        raise ValueError("Upscaler option is already installed")
    if not {"Graphics", "Resolution", "m_options_list", "veil_native_hardware_scaling"}.issubset(
        value for value in constants if isinstance(value, str)
    ):
        raise ValueError("Expected the Veil Resolution and Graphics menus")
    if root["instructions"][-1]["opcode_name"] != "RETURN":
        raise ValueError("Unrecognized Veil options initialization")

    data = patch_named_template(data, root)
    data, getter = append_upscaler_callbacks(data)
    parsed = parse_bytes(data)
    root = parsed["chunk"]["root_function"]
    base = root["maximum_stack_size"]
    call, section, row, value, field, second, third = range(base, base + 7)

    code = Code(root)
    code.op("NEWTABLE", value, len(UPSCALER_CHOICES), 0)
    code.load(field, UPSCALER_CHOICES[0])
    code.load(second, UPSCALER_CHOICES[1])
    code.load(third, UPSCALER_CHOICES[2])
    code.op("SETLIST", value, len(UPSCALER_CHOICES), 1)
    code.wide("SETGLOBAL", value, code.index(UPSCALER_LABELS))

    def set_row(name, literal=None):
        if literal is not None:
            code.load(value, literal)
        code.load(field, name)
        code.op("SETTABLE_S", row, field, value)

    code.glob(call, "table")
    code.load(row, "insert")
    code.op("GETTABLE_S", call, call, row)
    code.op("DATA")
    code.op("DATA")
    code.glob(section, "m_options_list")
    code.field(section, section, "Resolution")
    code.op("NEWTABLE", row, 0, 8)
    set_row("id", UPSCALER_KEY)
    set_row("display", "Upscaler")
    set_row("default", 1)
    code.wide("CLOSURE", value, getter)
    set_row("get")
    code.wide("CLOSURE", value, getter + 1)
    set_row("callback")

    code.op("NEWTABLE", value, len(UPSCALER_CHOICES), 0)
    code.load(field, 0)
    code.load(second, 1)
    code.load(third, 2)
    code.op("SETLIST", value, len(UPSCALER_CHOICES), 1)
    set_row("params")

    code.op("NEWTABLE", value, len(UPSCALER_CHOICES), 0)
    code.load(field, UPSCALER_CHOICES[0])
    code.load(second, UPSCALER_CHOICES[1])
    code.load(third, UPSCALER_CHOICES[2])
    code.op("SETLIST", value, len(UPSCALER_CHOICES), 1)
    set_row("display_vals")

    code.op("NEWTABLE", value, 0, 2)
    code.op("LOADBOOL", field, 1, 0)
    for menu in ("main", "ledger"):
        code.load(second, menu)
        code.op("SETTABLE_S", value, second, field)
    set_row("menu_type")

    code.op("CALL_I", call, 3, 1)

    start, end, replacement = insert(data, root, len(root["instructions"]) - 1, code, base + 7)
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
