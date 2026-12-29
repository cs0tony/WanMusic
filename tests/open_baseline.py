"""Verify desktop/package separation."""
import argparse
from pathlib import Path


def audit(runtime):
    assert runtime.is_dir()
    for pattern in ("plugin.json", "sources.json", "player_data.db", "WanMusic.ini"):
        assert not list(runtime.rglob(pattern)), pattern
    print("PASS: desktop runtime contains no music source packages or user settings")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    args = parser.parse_args()
    audit(args.binary.parents[2] if args.binary.parent.name == "MacOS" else args.binary.parent)
