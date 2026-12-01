"""Append the optional transformation's scripts to the player's local BLUS30663 data."""
import argparse
import hashlib
from pathlib import Path
import struct
import zlib


SOURCE_SHA = "914b17990c53b7d09d41c6e338e071ccf8d2400302689c796520772ab2d2d544"
FORMS = (
    (1, "g_usm", "atk_us", "switch_ultspidermonkey"),
    (2, "g_uhm", "atk_uh", "switch_ulthumongousaur"),
    (3, "g_uec", "atk_ue", "switch_ultecho"),
    (4, "g_usf", "atk_uf", "switch_ultswampfire"),
    (5, "g_ubc", "atk_ub", "switch_ultbigchill"),
)


def crc(name):
    return zlib.crc32(name.lower().encode("ascii"))


def words(*values):
    return struct.pack(f">{len(values)}I", *values)


def op(code, a=0, b=0, c=0):
    return c << 24 | b << 16 | a << 8 | code


def get(register, name):
    return words(op(7, register), crc(name))


def put(register, name):
    return words(op(8, register), crc(name))


def number(register, value):
    return words(op(3, register)) + struct.pack(">f", value)


def string(register, value):
    data = value.encode("ascii") + b"\0"
    return words(op(4, register)) + data.ljust((len(data) + 3) & ~3, b"\0")


def method(receiver, scratch, function, base, args, result):
    return words(op(0x17, receiver, scratch), crc(function), op(0x20, scratch, base, args), result)


def actor():
    return (get(9, "player") + get(6, "player") +
            method(6, 0, "person", 9, 1, 1))


def load(kind, directory, filename, callback):
    return (get(9, "missionmgr") + get(6, "missionmgr") +
            method(6, 0, "getcurrentmission", 9, 1, 1) +
            words(op(6, 1, 9)) + string(10, directory) + string(11, filename) +
            get(12, callback) + get(13, "missionmgr") + get(6, "missionmgr") +
            method(6, 2, "getcurrentmission", 13, 1, 3) +
            method(3, 4, kind, 9, 4, 5))


def transform_clone(code, form):
    instructions = bytearray(code)
    # Use the same instructions as the original form switch, with only the
    # operand of its actor-specific outgoing damage setter changed.
    marker = words(crc("setdamagemultiplier"))
    at = instructions.index(marker)
    if instructions[at - 40:at - 36] != struct.pack(">f", 1.0):
        raise ValueError(f"unexpected damage multiplier in form {form}")
    instructions[at - 40:at - 36] = struct.pack(">f", 0.85)
    return number(16, form) + put(16, "preultimateform") + instructions


def generate(source):
    if hashlib.sha256(source).hexdigest() != SOURCE_SHA:
        raise ValueError("Os scripts do disco precisam ser da edição BLUS30663 verificada.")
    magic, count = struct.unpack_from(">II", source)
    original = {}
    position = 8
    for _ in range(count):
        key, argc, length = struct.unpack_from(">III", source, position)
        start = position + 12
        position = start + length * 4
        original[key] = argc, source[start:position]
    if magic != 0x1BADBABE or position != len(source):
        raise ValueError("Unexpected script container")

    scripts = {}
    stop = words(0x21)
    scripts["ben10_ultimate_probe"] = (
        get(9, "player") + get(6, "player") +
        method(6, 0, "isabletotransform", 9, 1, 1) + put(1, "ben10_ultimate_allowed") +
        actor() + words(op(6, 1, 9)) + method(1, 0, "isdead", 9, 1, 2) +
        put(2, "ben10_ultimate_dead") +
        actor() + words(op(6, 1, 9)) + method(1, 0, "getenergy", 9, 1, 2) +
        put(2, "ben10_ultimate_energy") +
        words(op(7, 12), 0xB9FF3CBE, op(7, 9), 0xB9FF3CBE) +
        method(9, 0, "ispaused", 12, 1, 2) + put(2, "ben10_ultimate_paused") +
        stop
    )
    scripts["ben10_ultimate_charge"] = (
        actor() + words(op(6, 1, 9)) + get(10, "ben10_ultimate_energy") +
        method(1, 0, "setenergy", 9, 2, 2) + stop
    )
    for form, model, attack, switch in FORMS:
        model_cb, attack_cb = (f"ben10_ultimate_{kind}_{form}" for kind in ("model", "attack"))
        for callback in (model_cb, attack_cb):
            scripts[callback] = number(3, 1) + put(3, callback + "_ready") + stop
        scripts[f"ben10_ultimate_load_{form}"] = (
            number(3, 0) + put(3, model_cb + "_ready") + put(3, attack_cb + "_ready") +
            load("loaddata", "global", model, model_cb) +
            load("loaddesc", "global", f"scripts/{attack}.ddf", attack_cb) + stop
        )
        argc, code = original[crc(switch)]
        assert argc == 0
        scripts[f"ben10_ultimate_switch_{form}"] = transform_clone(code, form)

    result = bytearray(words(magic, count + len(scripts)) + source[8:])
    for name, code in scripts.items():
        key = crc(name)
        assert not len(code) % 4 and key not in original
        result += words(key, 0, len(code) // 4) + code
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.write_bytes(generate(args.source.read_bytes()))


if __name__ == "__main__":
    main()
