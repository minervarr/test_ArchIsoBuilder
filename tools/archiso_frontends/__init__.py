"""Developer front ends (CLI and GTK GUI) of the Minerva archiso builder.

They drive the PYTHON REFERENCE core (../reference_python/archiso_creation), the oracle of the conformance
tests. The shipping core is the C++ library of src_ArchIsoBuilder. profiles/ and assets/ come from
src_ArchIsoBuilder.
"""

import os
import sys
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parents[1]
REFERENCE_DIR = TOOLS_DIR.parent / "reference_python"
# src_ArchIsoBuilder: profiles/ and assets/. Override with AIC_SRC_DIR.
REPO_ROOT = Path(
    os.environ.get("AIC_SRC_DIR") or TOOLS_DIR.parents[1] / "src_ArchIsoBuilder"
).resolve()
if str(REFERENCE_DIR) not in sys.path:
    sys.path.insert(0, str(REFERENCE_DIR))

# The reference module finds its assets relative to its own file; point it at src_ArchIsoBuilder/assets.
from archiso_creation import render as _render  # noqa: E402

_render.ASSETS = REPO_ROOT / "assets"
