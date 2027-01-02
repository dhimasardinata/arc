"""Run Arc scenarios from Python. Standard library only.

    import arclab

    lab = arclab.Lab(open("scenarios/greenhouse.arc").read(), {"target": "26 degC"})
    lab.run()
    print(lab.measures()["energy_used"], lab.held())

Build the library first: tools/engine.sh build
"""

import ctypes
import json
import math
import os
import pathlib
import struct

_double = ctypes.c_double
_u32 = ctypes.c_uint32
_ptr = ctypes.c_void_p


def _load() -> ctypes.CDLL:
    home = pathlib.Path(__file__).resolve().parents[2]
    lib = ctypes.CDLL(os.environ.get("ARC_LIBRARY", str(home / "build/engine/libarc.so")))
    shapes = {
        "arc_open": (_ptr, [ctypes.c_char_p, _u32, ctypes.c_char_p, _u32, _double, _double, _u32]),
        "arc_close": (None, [_ptr]),
        "arc_ready": (_u32, [_ptr]),
        "arc_text": (_ptr, [_ptr]),
        "arc_size": (_u32, [_ptr]),
        "arc_fault": (None, [_ptr]),
        "arc_describe": (None, [_ptr]),
        "arc_notes": (None, [_ptr]),
        "arc_report": (None, [_ptr]),
        "arc_threads": (None, [_ptr, _u32]),
        "arc_run": (_u32, [_ptr, _double, _double]),
        "arc_now": (_double, [_ptr]),
        "arc_rows": (_ptr, [_ptr]),
        "arc_rows_size": (_u32, [_ptr]),
        "arc_rows_clear": (None, [_ptr]),
        "arc_poke": (_double, [_ptr, ctypes.c_char_p, _u32, _double, _double]),
        "arc_peek": (_double, [_ptr, ctypes.c_char_p, _u32]),
        "arc_save": (_u32, [_ptr]),
        "arc_image": (_ptr, [_ptr]),
        "arc_restore": (_u32, [_ptr, ctypes.c_char_p, _u32]),
    }
    for name, (result, args) in shapes.items():
        getattr(lib, name).restype = result
        getattr(lib, name).argtypes = args
    return lib


class ScenarioError(Exception):
    """The scenario does not compile, or its run failed."""


class Lab:
    """One compiled scenario and its world. Not for use from several threads."""

    _lib = None

    def __init__(self, source: str, values: dict | None = None, seed: int = -1, max_work: float = 0, threads: int = 1):
        """`values` override parameters: text with a unit, or a float in SI units.

        `threads` may speed up large arrays; 0 means every core. Results do not change.
        """
        self._world = None
        if Lab._lib is None:
            Lab._lib = _load()
        lines = []
        for name, value in (values or {}).items():
            exact = not isinstance(value, str)
            lines.append(f"{name}=" + ("#" + struct.pack(">d", value).hex() if exact else value))
        text = source.encode()
        sets = "\n".join(lines).encode()
        self._world = self._lib.arc_open(text, len(text), sets, len(sets), seed, max_work, 0)
        if not self._lib.arc_ready(self._world):
            fault = self._json("arc_fault")
            raise ScenarioError(f"line {fault['line']}: {fault['message']}")
        self._lib.arc_threads(self._world, threads)
        self.about = self._json("arc_describe")
        self.columns = ["time"] + [column["name"] for column in self.about["columns"]]
        self.rows: list[tuple[float, ...]] = []

    def __enter__(self) -> "Lab":
        return self

    def __exit__(self, *_: object) -> None:
        self.close()

    def __del__(self) -> None:
        self.close()

    def close(self) -> None:
        if self._world:
            self._lib.arc_close(self._world)
            self._world = None

    def _handle(self) -> int:
        if not self._world:
            raise ValueError("this lab is closed")
        return self._world

    def _json(self, call: str) -> dict:
        getattr(self._lib, call)(self._handle())
        return json.loads(ctypes.string_at(self._lib.arc_text(self._world), self._lib.arc_size(self._world)))

    @property
    def now(self) -> float:
        return self._lib.arc_now(self._handle())

    def run(self, until: float | None = None) -> "Lab":
        """Run to an absolute time in seconds; by default to the scenario's end."""
        end = self.about["span"] if until is None else until
        width = len(self.columns)
        while True:
            status = self._lib.arc_run(self._handle(), end, 0)
            size = self._lib.arc_rows_size(self._world)
            if size:
                raw = ctypes.string_at(self._lib.arc_rows(self._world), size * 8)
                flat = struct.unpack(f"{size}d", raw)
                self.rows += [flat[i : i + width] for i in range(0, size, width)]
                self._lib.arc_rows_clear(self._world)
            if status == 4:
                raise ScenarioError(self.report()["why"])
            if status != 1:
                return self

    def report(self) -> dict:
        return self._json("arc_report")

    def measures(self) -> dict[str, float]:
        """Measures in SI units."""
        return {m["name"]: m["value"] for m in self.report()["measures"]}

    def held(self) -> bool:
        return all(e["held"] for e in self.report()["expects"])

    def column(self, name: str) -> list[float]:
        at = self.columns.index(name)
        return [row[at] for row in self.rows]

    def get(self, name: str) -> float:
        raw = name.encode()
        value = self._lib.arc_peek(self._handle(), raw, len(raw))
        if math.isnan(value):
            raise KeyError(name)
        return value

    def set(self, name: str, value: float, at: float | None = None) -> None:
        """Change a value, in SI units, at a time in seconds or right away."""
        raw = name.encode()
        when = -1.0 if at is None else round(at * 1e9)
        if self._lib.arc_poke(self._handle(), raw, len(raw), value, when) < 0:
            raise KeyError(name)

    def save(self) -> bytes:
        size = self._lib.arc_save(self._handle())
        return ctypes.string_at(self._lib.arc_image(self._world), size)

    def restore(self, image: bytes) -> None:
        if not self._lib.arc_restore(self._handle(), image, len(image)):
            raise ValueError("this snapshot is damaged or belongs to another scenario")
        # Forget what was recorded after the snapshot.
        self.rows = [row for row in self.rows if row[0] <= self.now]
