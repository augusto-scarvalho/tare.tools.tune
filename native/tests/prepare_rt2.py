"""Run after tvb --v2, passing the exported file. Write decoded fixtures beside it."""
import json
import sys
from pathlib import Path

import numpy as np

from tare.tools.tune.speech import concat, tvb


def prepare(path: Path):
    header, sections = tvb.read(path)
    assert header["version"] == 2
    b = concat.bank(header["name"])
    plan = sections.pop("plan")
    assert plan["phones"] == b.ph and plan["durations"] == b.meta["durations"]
    assert plan["intonation"] == (concat.prosody(plan["lang"]).get("intonation") or b.meta.get("intonation"))
    assert plan["bands"] == header["bands"] and plan["pitch"] == b.pitch and plan["tract"] == b.tract
    old, frames = tvb.read(tvb.export(b.name, path.with_suffix(".v1.tvb")))
    assert old["version"] == 1 and frames.keys() == sections.keys()
    for name, expected in (("f0", b.f0), ("env", b._env8), ("ap", np.round(b.ap * 255))):
        np.testing.assert_array_equal(expected, sections[name])
        np.testing.assert_array_equal(frames[name], sections[name])
        sections[name].tofile(path.with_suffix("." + name))
    path.with_suffix(".plan").write_text(json.dumps(plan, ensure_ascii=False), encoding="utf-8")
    print(f"{path.stat().st_size} bytes, {len(b.ph)} phones, {len(b.f0)} frames, TVB1 and TVB2 OK")


if __name__ == "__main__":
    prepare(Path(sys.argv[1]))
