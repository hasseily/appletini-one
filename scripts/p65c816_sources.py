"""Production accelerator RTL in standalone simulator compile order."""

from pathlib import Path
from shutil import which


_manifest = Path(__file__).resolve().parents[1] / "hdl/hdl_sources.txt"
SOURCES = [line.removeprefix("../") for line in _manifest.read_text().splitlines()
           if line.startswith("../third_party/p65c816/")]

def xsim_glbl(xvlog):
    """Xilinx global startup signals used by the 7-series clock buffer."""
    return str(Path(which(str(xvlog)) or xvlog).resolve().parents[1]
               / "data/verilog/src/glbl.v")
