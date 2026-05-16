from pathlib import Path

from ml_preparation import PatternType, Settings
from ml_preparation.config import (
    get_pattern_config,
    get_txt_generation_config,
    log_header,
    log_kv,
)
from ml_preparation.data import clear_txt_batches, get_txt_dir, prepare_txt_batches
from ml_preparation.prepare import get_layer_count_from_cpp
from ml_preparation.utils import list_txt_batches

Settings.ICT_PATH = "HCMOS10LP_rctyp.ict"

Settings.TXT_FOLDER = "batches"

AVAILABLE_PATTERNS = [
    PatternType.Pattern4WireRight,
]

OVERWRITE_EXISTING_TXT = False

def _expected_txt_batches(pattern_type: PatternType) -> int:
    generation_config = get_txt_generation_config(pattern_type=pattern_type)
    return int(generation_config["n_batches"])

def _generate_txt_for_pattern_layer(
    *,
    pattern_type: PatternType,
    metal_layer_number: int,
) -> list[str]:
    pattern_name = get_pattern_config(pattern_type)["name"]
    expected_n_batches = _expected_txt_batches(pattern_type)

    txt_dir = get_txt_dir(metal_layer_number, pattern_type)
    existing_txt = list_txt_batches(txt_dir)

    print()
    print(f"[txt] metal_{metal_layer_number}/{pattern_name}")
    print(f"[txt] target_dir: {txt_dir}")
    print(f"[txt] expected files: {expected_n_batches}")
    print(f"[txt] existing files: {len(existing_txt)}")

    if existing_txt and not OVERWRITE_EXISTING_TXT:
        if len(existing_txt) >= expected_n_batches:
            print(
                f"[txt] skip: already have {len(existing_txt)} txt files "
                f"(needed {expected_n_batches})"
            )
            return existing_txt[:expected_n_batches]

        raise RuntimeError(
            f"Target folder already contains only {len(existing_txt)} txt files, "
            f"but {expected_n_batches} are needed: {txt_dir}\n"
            f"To avoid overwriting old data, generation was stopped. "
            f"Either clean this folder manually or set OVERWRITE_EXISTING_TXT = True."
        )

    if existing_txt and OVERWRITE_EXISTING_TXT:
        clear_txt_batches(txt_dir)

    txt_paths, _ = prepare_txt_batches(
        pattern_type=pattern_type,
        metal_layer_number=metal_layer_number,
        txt_folder=txt_dir,
        txt_mode="generate",
        generation_kwargs=None,
    )

    if len(txt_paths) != expected_n_batches:
        raise RuntimeError(
            f"Expected {expected_n_batches} txt files in {txt_dir}, "
            f"but got {len(txt_paths)}"
        )

    return txt_paths

def generate_txt_only() -> list[str]:
    Settings.TXT_MODE = "generate"
    Settings.RESET_TXT_FOLDER_ON_GENERATE = False

    layer_count = get_layer_count_from_cpp()

    log_header("ГЕНЕРАЦИЯ ТОЛЬКО TXT БАТЧЕЙ")
    log_kv("ict_path", Settings.ICT_PATH)
    log_kv("txt_root_folder", Settings.TXT_FOLDER)
    log_kv("layer_count", layer_count)
    log_kv("available_patterns", AVAILABLE_PATTERNS)
    log_kv("overwrite_existing_txt", OVERWRITE_EXISTING_TXT)

    all_txt_paths: list[str] = []

    for metal_layer_number in range(1, layer_count + 1):
        for pattern_type in AVAILABLE_PATTERNS:
            txt_paths = _generate_txt_for_pattern_layer(
                pattern_type=pattern_type,
                metal_layer_number=metal_layer_number,
            )
            all_txt_paths.extend(txt_paths)

    log_header("TXT ГЕНЕРАЦИЯ ЗАВЕРШЕНА")
    log_kv("total_txt_files", len(all_txt_paths))

    return all_txt_paths

if __name__ == "__main__":
    generate_txt_only()
