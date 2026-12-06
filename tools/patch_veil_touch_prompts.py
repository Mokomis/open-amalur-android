"""Expose Dispel Ward splash and message-box modals (Contract Boards, prompts) to Android touch."""
from argparse import ArgumentParser
from hashlib import sha256
from pathlib import Path
from struct import iter_unpack, pack, pack_into, unpack_from

from amalur_script import parse_bytes
from fit_veil_inventory import insert_callback, mark_window
from mark_veil_portraits import Code, constant_value

DISPEL_SPLASH = 1714071
DISPEL_SPLASH_HASH = "9baa2de2ccc024e2c5d9facab7fe30257cb967eb31f6c307bce6fd159181a2b5"
MESSAGE_BOX = 77766
MESSAGE_BOX_HASH = "0823f22c76046394b24eec8dabc08607aaebdaa4423dea95a3e7560699ccb9f6"
PC_UI_CONFIG = 283690


def select_message_box_row(fn):
    # Android touch can deliver CLICKED before ENTER updates the highlighted row.
    # Resolve and select the tapped choice right before the stock 'a' confirm.
    r = fn["maximum_stack_size"]
    code = Code(fn)
    code.glob(r, "m_list")
    code.op("SELF", r, r, code.index("get_button_id") + 256)
    code.op("MOVE", r + 2, 1, 0)
    code.op("CALL_I", r, 3, 2)
    code.op("TEST", r)
    code.jump("done")
    code.glob(r + 1, "set_selection")
    code.op("MOVE", r + 2, r, 0)
    code.op("CALL_I", r + 1, 2, 1)
    code.mark("done")
    return code, r + 3


def allow_message_box_footer_clicks(script):
    # child[23] gates button-rose clicks behind get_ui_config() == 283690 (PC layout).
    # Touch gameplay runs in controller layout, so bypass the early return at pc 5
    # by rewriting pc 3 (EQ 1, r4, 283690) into an unconditional JMP +2 to pc 6.
    parsed = parse_bytes(script)
    fn = parsed["chunk"]["root_function"]["children"][23]
    eq = fn["instructions"][3]
    ret = fn["instructions"][5]
    if (eq["opcode_name"] != "EQ" or eq["C_raw"] < 256 or
            constant_value(fn["constants"][eq["C_raw"] - 256]) != PC_UI_CONFIG or
            ret["opcode_name"] != "RETURN"):
        raise ValueError("Unrecognized message_box_win button-rose click guard")
    output = bytearray(script)
    # Havok Script JMP encoding (matches mark_veil_portraits.Code.finish):
    # displacement + 65535 in bits 8..24, reusing ins[4]'s JMP opcode word.
    jmp = fn["instructions"][4]
    if jmp["opcode_name"] != "JMP":
        raise ValueError("Unrecognized message_box_win button-rose jump")
    word = (int(jmp["word_hex"], 16) & 0xfe0000ff) | ((65535 + 2) << 8)
    pack_into(">I", output, eq["file_offset"], word)
    return bytes(output)


def patch_batch(batch):
    count, = unpack_from("<I", batch)
    end = 4 + 8 * count
    offset = end
    headers, scripts, seen = [], [], set()
    for key, size in iter_unpack("<II", batch[4:end]):
        script = batch[offset:offset + size]
        offset += size
        if key == DISPEL_SPLASH:
            if key in seen or sha256(script).hexdigest() != DISPEL_SPLASH_HASH:
                raise ValueError("Unrecognized Dispel Ward splash script")
            seen.add(key)
            script = mark_window(script, 7, "VeilModal", 13, 58)
            parse_bytes(script)
        elif key == MESSAGE_BOX:
            if key in seen or sha256(script).hexdigest() != MESSAGE_BOX_HASH:
                raise ValueError("Unrecognized message_box_win script")
            seen.add(key)
            script = mark_window(script, 19, "VeilMessageBox", 13, 34)
            script = insert_callback(script, 22, 19, select_message_box_row)
            script = allow_message_box_footer_clicks(script)
            parse_bytes(script)
        headers.append(pack("<II", key, len(script)))
        scripts.append(script)
    if seen != {DISPEL_SPLASH, MESSAGE_BOX} or offset != len(batch):
        raise ValueError("Incomplete Veil script batch")
    return batch[:4] + b"".join(headers + scripts)


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("batch", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.write_bytes(patch_batch(args.batch.read_bytes()))
