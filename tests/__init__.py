from __future__ import annotations

import os
import sys
from pathlib import Path

# Split layout: profiles/ and assets/ live in the sibling repository src_ArchIsoBuilder (env AIC_SRC_DIR);
# the Python core under test is the reference copy in ../reference_python.
REPO = Path(os.environ.get("AIC_SRC_DIR") or Path(__file__).resolve().parents[2] / "src_ArchIsoBuilder")
REFERENCE = Path(__file__).resolve().parents[1] / "reference_python"
for entry in (REFERENCE, Path(__file__).resolve().parents[1] / "tools"):
    if str(entry) not in sys.path:
        sys.path.insert(0, str(entry))
from archiso_creation import render as _render  # noqa: E402

_render.ASSETS = REPO / "assets"
