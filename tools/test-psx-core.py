#!/usr/bin/env python3
"""Exercise a Linux PCSX ReARMed core with an authorized disc or playlist."""

import argparse
import ctypes as C
import os
from pathlib import Path
import tempfile


class Game(C.Structure):
    _fields_ = [("path", C.c_char_p), ("data", C.c_void_p), ("size", C.c_size_t), ("meta", C.c_char_p)]


class AV(C.Structure):
    _fields_ = [("base_width", C.c_uint), ("base_height", C.c_uint), ("max_width", C.c_uint),
                ("max_height", C.c_uint), ("aspect", C.c_float), ("fps", C.c_double), ("rate", C.c_double)]

class Variable(C.Structure):
    _fields_ = [("key", C.c_char_p), ("value", C.c_char_p)]


class Disk(C.Structure):
    _fields_ = [
        ("eject", C.CFUNCTYPE(C.c_bool, C.c_bool)), ("is_ejected", C.CFUNCTYPE(C.c_bool)),
        ("index", C.CFUNCTYPE(C.c_uint)), ("select", C.CFUNCTYPE(C.c_bool, C.c_uint)),
        ("count", C.CFUNCTYPE(C.c_uint)), ("replace", C.c_void_p), ("add", C.c_void_p),
    ]


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("core", type=Path)
parser.add_argument("game", type=Path)
parser.add_argument("--bios-dir", type=Path)
parser.add_argument("--second-disc", action="store_true")
args = parser.parse_args()
core = C.CDLL(str(args.core.resolve()))


def signature(name, result, *parameters):
    method = getattr(core, name)
    method.argtypes = parameters
    method.restype = result
    return method


with tempfile.TemporaryDirectory() as temporary:
    bios = os.fsencode(args.bios_dir.resolve() if args.bios_dir else temporary)
    saves = os.fsencode(temporary)
    counts = {"video": 0, "audio": 0, "pad": 0, "analog": 0}
    disk = None

    @C.CFUNCTYPE(C.c_bool, C.c_uint, C.c_void_p)
    def environment(command, data):
        global disk
        if command in (9, 31):
            C.cast(data, C.POINTER(C.c_char_p))[0] = bios if command == 9 else saves
            return True
        if command in (3, 17):
            C.cast(data, C.POINTER(C.c_bool))[0] = command == 3
            return True
        if command == 10:
            return C.cast(data, C.POINTER(C.c_uint))[0] in (0, 1, 2)
        if command == 13:
            disk = Disk.from_buffer_copy(C.string_at(data, C.sizeof(Disk)))
            return True
        if command == 15:
            variable = C.cast(data, C.POINTER(Variable)).contents
            variable.value = {b"pcsx_rearmed_memcard1": b"libretro", b"pcsx_rearmed_memcard2": b"disabled"}.get(variable.key)
            return bool(variable.value)
        return command in (11, 16, 32, 35, 37, 51 | 0x10000)

    @C.CFUNCTYPE(None, C.c_void_p, C.c_uint, C.c_uint, C.c_size_t)
    def video(pixels, width, height, pitch):
        if pixels and width and height and pitch >= width * 2:
            counts["video"] += 1

    @C.CFUNCTYPE(C.c_size_t, C.c_void_p, C.c_size_t)
    def audio(samples, frames):
        if samples:
            counts["audio"] += frames
        return frames

    @C.CFUNCTYPE(None)
    def poll():
        counts["pad"] += 1

    @C.CFUNCTYPE(C.c_int16, C.c_uint, C.c_uint, C.c_uint, C.c_uint)
    def input_state(port, device, index, button):
        if device == 5:
            counts["analog"] += 1
        return 0

    signature("retro_set_environment", None, type(environment))(environment)
    signature("retro_set_video_refresh", None, type(video))(video)
    signature("retro_set_audio_sample_batch", None, type(audio))(audio)
    signature("retro_set_input_poll", None, type(poll))(poll)
    signature("retro_set_input_state", None, type(input_state))(input_state)
    core.retro_init()
    game = Game(os.fsencode(args.game.resolve()), None, 0, None)
    assert signature("retro_load_game", C.c_bool, C.POINTER(Game))(C.byref(game))
    for port in (0, 1):
        signature("retro_set_controller_port_device", None, C.c_uint, C.c_uint)(port, 517)
    av = AV()
    signature("retro_get_system_av_info", None, C.POINTER(AV))(C.byref(av))
    for _ in range(220):
        core.retro_run()
    assert counts["video"] and counts["audio"] and counts["pad"] and counts["analog"], counts

    card_size = signature("retro_get_memory_size", C.c_size_t, C.c_uint)(0)
    card = signature("retro_get_memory_data", C.c_void_p, C.c_uint)(0)
    assert card_size == 131072 and card and C.string_at(card, 2) == b"MC"
    state_size = signature("retro_serialize_size", C.c_size_t)()
    state = C.create_string_buffer(state_size)
    assert signature("retro_serialize", C.c_bool, C.c_void_p, C.c_size_t)(state, state_size)
    assert signature("retro_unserialize", C.c_bool, C.c_void_p, C.c_size_t)(state, state_size)

    if args.second_disc:
        assert disk and disk.count() > 1 and disk.eject(True)
        assert disk.is_ejected() and disk.select(1) and disk.eject(False) and disk.index() == 1
        for _ in range(120):
            core.retro_run()
    core.retro_unload_game()
    core.retro_deinit()
    print(f"{args.game.name}: {av.fps:.2f} Hz, {av.rate:.0f} Hz audio, {counts}, "
          f"memory card {card_size} bytes, state {state_size} bytes"
          + (", disk switch verified" if args.second_disc else ""))
