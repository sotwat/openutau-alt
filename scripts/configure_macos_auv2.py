"""Install the AU wrapper's generated declaration into the distributable bundle."""
import plistlib
import sys
from pathlib import Path


def configure(generated: Path, destination: Path) -> None:
    metadata = plistlib.loads(generated.read_bytes())
    component, = metadata["AudioComponents"]
    if not component.get("factoryFunction"):
        raise ValueError("The AU declaration is missing its factory symbol")
    component["sandboxSafe"] = False
    destination.write_bytes(plistlib.dumps(metadata, sort_keys=False))


if __name__ == "__main__":
    configure(Path(sys.argv[1]), Path(sys.argv[2]))
