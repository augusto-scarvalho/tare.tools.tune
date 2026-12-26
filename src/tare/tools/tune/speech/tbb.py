"""Export the packaged bark analyses as a little-endian TBB1 bank."""
import argparse
import json
import struct
from pathlib import Path

import numpy as np

from .vocoder import AP_BANDS, BANDS, DATA


def export(path: Path | str) -> Path:
    path = Path(path)
    with np.load(DATA) as bank:
        clips = []
        for m in json.loads(bank["meta"].tobytes()):
            name = f"{m['kind']}/{m['voice']}/{Path(m['ref']).stem}"
            clips.append(dict(name=name, **{k: m[k] for k in ("kind", "voice", "tract", "pitch", "start", "frames")}))
        f0 = bank["f0"].astype("<f4", copy=False)
        env, ap = bank["env"], bank["ap"]
        n = len(f0)
        if env.shape != (n, BANDS) or ap.shape != (n, AP_BANDS) or env.dtype != "u1" or ap.dtype != "u1":
            raise ValueError("unexpected bark analysis format")
        header = json.dumps(dict(version=1, bands=BANDS, ap_bands=AP_BANDS, total_frames=n, clips=clips),
                            ensure_ascii=False, allow_nan=False, separators=(",", ":")).encode("utf-8")
        with path.open("wb") as out:
            out.write(struct.pack("<4sI", b"TBB1", len(header)))
            out.write(header)
            for track in (f0, env, ap):
                out.write(track.tobytes())
    return path


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("out", type=Path)
    export(parser.parse_args().out)
