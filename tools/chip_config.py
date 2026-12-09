"""Load and resolve AC79 chip profiles from platform/ac79/chips.json."""

from __future__ import annotations

import json
from pathlib import Path


def load_chip_profile(project_dir: Path | str, chip_name: str) -> dict:
    """Resolve chip profile by merging families[family] and chips[chip_name]."""
    chips_path = Path(project_dir) / "platform" / "ac79" / "chips.json"
    if not chips_path.is_file():
        raise FileNotFoundError(f"Chip definitions not found: {chips_path}")

    with open(chips_path, "r", encoding="utf-8") as fh:
        data = json.load(fh)

    key = chip_name.strip().lower()
    chips = data.get("chips", {})
    if key not in chips:
        supported = ", ".join(sorted(chips.keys()))
        raise KeyError(f"Unknown chip '{chip_name}' in {chips_path} (supported: {supported})")

    chip_entry = chips[key]
    family_name = str(chip_entry.get("family", "")).strip().lower()
    family_entry = data.get("families", {}).get(family_name, {})

    merged = dict(family_entry)
    merged.update(chip_entry)
    merged["chip"] = key
    merged["family"] = family_name

    features = dict(family_entry.get("features", {}))
    features.update(chip_entry.get("features", {}))
    merged["features"] = features
    return merged


def chip_cpp_defines(profile: dict) -> list[tuple[str, str]]:
    """Return preprocessor (name, value) tuples describing the resolved chip."""
    chip_upper = str(profile["chip"]).upper()
    family_upper = str(profile["family"]).upper()
    sram_size = int(profile.get("sram_size", 523776))
    sdram_size = int(profile.get("sdram_size", 0))
    internal_flash_size = int(profile.get("internal_flash_size", 0))
    io_count = int(profile.get("io_count", 0))
    fusb = int(profile.get("fusb", 1))
    features = profile.get("features", {})

    defs: list[tuple[str, str]] = [
        (f"AC79_CHIP_{chip_upper}", "1"),
        (f"AC79_FAMILY_{family_upper}", "1"),
        ("AC79_SRAM_SIZE", str(sram_size)),
        ("AC79_SDRAM_SIZE", str(sdram_size)),
        ("AC79_HAS_SDRAM", "1" if sdram_size > 0 else "0"),
        ("AC79_INTERNAL_FLASH_SIZE", str(internal_flash_size)),
        ("AC79_HAS_INTERNAL_FLASH", "1" if internal_flash_size > 0 else "0"),
        ("AC79_IO_COUNT", str(io_count)),
        ("AC79_HAS_FUSB", "1" if fusb else "0"),
        ("AC79_HAS_HUSB", "1" if int(features.get("husb", 0)) else "0"),
        ("AC79_DVP_BITS", str(int(features.get("dvp_bits", 0)))),
        ("AC79_RGB_BITS", str(int(features.get("rgb_bits", 0)))),
        ("AC79_AUDIO_IN", str(int(features.get("audio_in", 0)))),
        ("AC79_DAC_COUNT", str(int(features.get("dac", 0)))),
        ("AC79_HAS_RTC_OSC", "1" if features.get("rtc_osc", False) else "0"),
    ]
    if sdram_size == 0:
        defs.append(("CONFIG_NO_SDRAM_ENABLE", "1"))
    return defs
