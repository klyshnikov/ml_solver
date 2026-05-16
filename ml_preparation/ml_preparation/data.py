import subprocess
from pathlib import Path

import numpy as np

from .config import (
    PatternType,
    Settings,
    get_pattern_config,
    get_txt_generation_config,
    log_kv,
    log_line,
    log_list_preview,
    log_subheader,
)
from .generator import generate_and_save
from .utils import ensure_dir, list_txt_batches


def get_txt_dir(metal_layer_number, pattern_type):
    cfg = get_pattern_config(pattern_type)
    pattern_name = cfg["name"]
    txt_dir = Path(Settings.TXT_FOLDER) / f"metal_{metal_layer_number}" / pattern_name
    ensure_dir(txt_dir)
    return txt_dir


def clear_txt_batches(txt_folder, pattern=None):
    pattern = pattern or Settings.TXT_GLOB
    paths = list(Path(txt_folder).glob(pattern))
    removed = 0
    for path in paths:
        if path.is_file():
            path.unlink()
            removed += 1
    log_line(f"[txt] cleared {removed} existing txt batch files from {txt_folder}")


def prepare_txt_batches(pattern_type, metal_layer_number, txt_folder=None, txt_mode=None, generation_kwargs=None):
    txt_folder = get_txt_dir(metal_layer_number, pattern_type) if txt_folder is None else txt_folder
    txt_mode = Settings.TXT_MODE if txt_mode is None else txt_mode

    ensure_dir(txt_folder)

    log_subheader("ПОДГОТОВКА TXT БАТЧЕЙ")
    log_kv("txt_mode", txt_mode)
    log_kv("txt_root_folder", Settings.TXT_FOLDER)
    log_kv("txt_folder", txt_folder)
    log_kv("metal_layer_number", metal_layer_number)
    log_kv("pattern_name", get_pattern_config(pattern_type)["name"])

    if txt_mode == "precomputed":
        txt_paths = list_txt_batches(txt_folder)
        log_kv("found_txt_batches", len(txt_paths))
        log_list_preview("txt batch files", [Path(p).name for p in txt_paths])

        if len(txt_paths) < 2:
            raise ValueError(
                f"Need at least 2 txt batches in {txt_folder}. "
                f"Found {len(txt_paths)} file(s): {txt_paths}"
            )

        return txt_paths, False

    if txt_mode == "generate":
        if Settings.RESET_TXT_FOLDER_ON_GENERATE:
            clear_txt_batches(txt_folder)

        cfg = get_pattern_config(pattern_type)
        gen_kwargs = get_txt_generation_config(
            pattern_type=pattern_type,
            extra_overrides=generation_kwargs,
        )

        gen_kwargs["out_dir"] = txt_folder
        gen_kwargs["d"] = cfg["generator_d"]

        log_kv("generator_d", cfg["generator_d"])
        log_kv("generation_kwargs", gen_kwargs)
        generate_and_save(**gen_kwargs)

        txt_paths = list_txt_batches(txt_folder)
        log_kv("generated_txt_batches", len(txt_paths))
        log_list_preview("generated txt batch files", [Path(p).name for p in txt_paths])

        if len(txt_paths) < 2:
            raise RuntimeError(
                f"TXT generation finished, but less than 2 txt batches were created in {txt_folder}: {txt_paths}"
            )

        return txt_paths, True

    raise ValueError(f"Unknown txt mode: {txt_mode}")


def get_caps_dir(metal_layer_number, pattern_type):
    cfg = get_pattern_config(pattern_type)
    pattern_name = cfg["name"]
    caps_dir = Path(Settings.CAPS_FOLDER) / f"metal_{metal_layer_number}" / pattern_name
    ensure_dir(caps_dir)
    return caps_dir


def build_caps_path(txt_path, metal_layer_number, pattern_type):
    txt_path = Path(txt_path)
    return get_caps_dir(metal_layer_number, pattern_type) / f"{txt_path.stem}.caps"


def _load_matrix_with_expected_columns(path, expected_columns, *, kind):
    path = Path(path)
    expected_columns = tuple(int(x) for x in expected_columns)
    arr = np.loadtxt(path, dtype=np.float32)
    arr = np.asarray(arr, dtype=np.float32)

    if arr.size == 0:
        raise ValueError(f"{kind} file is empty: {path}")

    if arr.ndim == 0:
        if 1 in expected_columns:
            return arr.reshape(1, 1)
        raise ValueError(
            f"{path} contains a single scalar, but expected columns are {expected_columns}"
        )

    if arr.ndim == 1:
        if expected_columns == (1,):
            return arr.reshape(-1, 1)

        for cols in expected_columns:
            if arr.size == cols:
                return arr.reshape(1, cols)

        expected_text = " or ".join(str(x) for x in expected_columns)
        raise ValueError(
            f"{path} has ambiguous 1D data with {arr.size} values; "
            f"expected {expected_text} columns"
        )

    if arr.ndim != 2:
        raise ValueError(f"{path} has unsupported shape {arr.shape}; expected a 2D table")

    if arr.shape[1] not in expected_columns:
        expected_text = " or ".join(str(x) for x in expected_columns)
        raise ValueError(f"{path} has {arr.shape[1]} columns, expected {expected_text}")

    return arr


def create_demo_caps_from_txt(txt_path, pattern_type, caps_path=None):
    cfg = get_pattern_config(pattern_type)
    features_count = cfg["features_count"]
    target_count = cfg["target_count"]

    txt_path = Path(txt_path)
    caps_path = Path(caps_path) if caps_path is not None else Path(Settings.CAPS_FOLDER) / f"{txt_path.stem}.caps"
    ensure_dir(caps_path.parent)

    X = _load_matrix_with_expected_columns(
        txt_path,
        (features_count,),
        kind="txt",
    )

    if X.shape[1] != features_count:
        raise ValueError(
            f"{txt_path} has {X.shape[1]} feature columns, expected {features_count} for {pattern_type}"
        )

    if pattern_type == PatternType.Pattern3Wire:
        x0, x1, x2, x3, x4 = [X[:, i] for i in range(5)]
        Y = np.column_stack([
            0.20 + 1.40 * x2 + 0.55 * x1 * x3 + 0.10 * x4,
            0.15 + 1.10 * np.abs(x1 - x2) + 0.35 * x0 * x4,
            0.18 + 0.90 * x0 + 0.60 * x3 + 0.20 * x2 * x4,
            0.25 + 0.80 * (x0 + x4) + 0.30 * (x2 ** 2),
        ])
    elif pattern_type == PatternType.Pattern5Wire:
        x = [X[:, i] for i in range(9)]
        Y = np.column_stack([
            0.20 + 1.20 * x[4] + 0.25 * x[3] * x[5],
            0.18 + 0.95 * np.abs(x[3] - x[4]) + 0.20 * x[2] * x[6],
            0.16 + 0.95 * np.abs(x[4] - x[5]) + 0.20 * x[1] * x[7],
            0.14 + 0.70 * (x[2] + x[6]) + 0.15 * x[0] * x[8],
            0.17 + 0.55 * (x[1] + x[7]) + 0.35 * (x[4] ** 2),
            0.22 + 0.45 * (x[0] + x[8]) + 0.30 * x[4] + 0.10 * x[2] * x[6],
        ])
    else:
        raise ValueError(f"Unsupported pattern type for stub caps generation: {pattern_type}")

    Y = np.clip(Y, 1e-8, None).astype(np.float32)
    np.savetxt(caps_path, Y, fmt="%.8f", delimiter=" ")
    log_line(
        f"[caps:stub] created {caps_path} from {txt_path.name} | "
        f"X_shape={tuple(X.shape)} -> Y_shape={tuple(Y.shape)}"
    )
    return str(caps_path)


def build_cpp_solver_command(txt_path, caps_path, pattern_type, metal_layer_number):
    if not Settings.CPP_SOLVER_BIN:
        raise ValueError(
            "For CAPS_MODE='generate_cpp' set Settings.CPP_SOLVER_BIN "
            "and, if needed, adjust build_cpp_solver_command(...)."
        )

    cfg = get_pattern_config(pattern_type)
    cmd = [
        str(Settings.CPP_SOLVER_BIN),
        "--txt", str(txt_path),
        "--caps", str(caps_path),
        "--pattern", cfg["name"],
        "--metal-layer", str(metal_layer_number),
    ]

    if Settings.CPP_SOLVER_EXTRA_ARGS:
        cmd.extend([str(x) for x in Settings.CPP_SOLVER_EXTRA_ARGS])

    return cmd


def run_cpp_solver(txt_path, pattern_type, metal_layer_number, caps_path=None):
    txt_path = Path(txt_path)

    if pattern_type == PatternType.Pattern1Wire:
        pattern_cli_name = "one_wire"
        pattern_folder_name = "1wire"
    elif pattern_type == PatternType.Pattern2WireLeft:
        pattern_cli_name = "two_wire_left"
        pattern_folder_name = "2wire_left"
    elif pattern_type == PatternType.Pattern2WireRight:
        pattern_cli_name = "two_wire_right"
        pattern_folder_name = "2wire_right"
    elif pattern_type == PatternType.Pattern3Wire:
        pattern_cli_name = "three_wire"
        pattern_folder_name = "3wire"
    elif pattern_type == PatternType.Pattern4WireLeft:
        pattern_cli_name = "four_wire_left"
        pattern_folder_name = "4wire_left"
    elif pattern_type == PatternType.Pattern4WireRight:
        pattern_cli_name = "four_wire_right"
        pattern_folder_name = "4wire_right"
    elif pattern_type == PatternType.Pattern5Wire:
        pattern_cli_name = "five_wire"
        pattern_folder_name = "5wire"
    else:
        raise ValueError(f"Unsupported pattern type: {pattern_type}")

    if caps_path is None:
        caps_dir = Path("caps") / f"metal_{metal_layer_number}" / pattern_folder_name
        caps_dir.mkdir(parents=True, exist_ok=True)
        caps_path = caps_dir / txt_path.with_suffix(".caps").name
    else:
        caps_path = Path(caps_path)
        caps_path.parent.mkdir(parents=True, exist_ok=True)

    cmd = [
        "./../../build/bin/ml_generator",
        "-t", pattern_cli_name,
        "-f", str(txt_path),
        "-o", str(caps_path),
        "-i", Settings.ICT_PATH,
        "-m", str(metal_layer_number),
    ]

    print("[CPP] Running solver:")
    print(" ".join(cmd))

    result = subprocess.run(
        cmd,
        check=True,
        capture_output=True,
        text=True,
        timeout=Settings.CPP_SOLVER_TIMEOUT_SEC,
    )

    if result.stdout.strip() and Settings.SHOW_CPP_SOLVER_STDOUT:
        print("[CPP stdout]")
        print(result.stdout)

    if result.stderr.strip() and Settings.SHOW_CPP_SOLVER_STDERR:
        print("[CPP stderr]")
        print(result.stderr)

    if not caps_path.exists():
        raise RuntimeError(f"C++ solver finished, but caps file was not created: {caps_path}")

    return str(caps_path)


def caps_mode_generates_files(caps_mode):
    return caps_mode in {"generate_stub", "generate_cpp"}


def getCaps(txt_path, pattern_type, metal_layer_number, caps_mode=None):
    caps_mode = Settings.CAPS_MODE if caps_mode is None else caps_mode

    txt_path = Path(txt_path)
    caps_path = build_caps_path(txt_path, metal_layer_number, pattern_type)

    if caps_mode == "precomputed":
        if not caps_path.exists():
            raise FileNotFoundError(f"Expected precomputed caps file does not exist: {caps_path}")
        log_line(f"[caps] using existing precomputed file: {caps_path}")
        return str(caps_path), False

    if caps_mode == "generate_stub":
        if not caps_path.exists():
            log_line(f"[caps] missing file -> generating via Python stub: {caps_path}")
            create_demo_caps_from_txt(str(txt_path), pattern_type, caps_path=str(caps_path))
            return str(caps_path), True
        log_line(f"[caps] reusing existing stub-generated file: {caps_path}")
        return str(caps_path), False

    if caps_mode == "generate_cpp":
        if not caps_path.exists():
            log_line(f"[caps] missing file -> generating via C++ solver: {caps_path}")
            run_cpp_solver(
                txt_path=str(txt_path),
                pattern_type=pattern_type,
                metal_layer_number=metal_layer_number,
                caps_path=str(caps_path),
            )
            return str(caps_path), True
        log_line(f"[caps] reusing existing cpp-generated file: {caps_path}")
        return str(caps_path), False

    raise ValueError(f"Unknown caps mode: {caps_mode}")


def count_missing_caps(txt_paths, pattern_type, metal_layer_number):
    count = 0
    for txt_path in txt_paths:
        caps_path = build_caps_path(txt_path, metal_layer_number, pattern_type)
        if not caps_path.exists():
            count += 1
    return count


def load_batch_XY(txt_path, caps_path, pattern_type):
    cfg = get_pattern_config(pattern_type)
    features_count = cfg["features_count"]
    target_count = cfg["target_count"]

    X = _load_matrix_with_expected_columns(
        txt_path,
        (features_count,),
        kind="txt",
    )

    C = _load_matrix_with_expected_columns(
        caps_path,
        (target_count, features_count + target_count),
        kind="caps",
    )

    if X.shape[1] != features_count:
        raise ValueError(f"{txt_path} has {X.shape[1]} feature columns, expected {features_count}")

    if C.shape[0] != X.shape[0]:
        raise ValueError(
            f"Row count mismatch between {txt_path} ({X.shape[0]}) and {caps_path} ({C.shape[0]})"
        )

    if C.shape[1] == target_count:
        Y = C
    elif C.shape[1] == features_count + target_count:
        Y = C[:, features_count:]
    else:
        raise ValueError(
            f"{caps_path} has {C.shape[1]} columns, expected either "
            f"{target_count} or {features_count + target_count}"
        )

    Y = np.abs(Y).astype(np.float32)
    log_line(
        f"[data] loaded batch {Path(txt_path).name} | "
        f"X_shape={tuple(X.shape)} | Y_shape={tuple(Y.shape)} | caps={Path(caps_path).name}"
    )
    return X.astype(np.float32), Y.astype(np.float32)


def load_many_batches(txt_paths, pattern_type, metal_layer_number, caps_mode=None, purpose="train"):
    X_all = []
    Y_all = []
    resolved_caps_paths = []
    generated_now_count = 0

    log_subheader(f"ЗАГРУЗКА БАТЧЕЙ ({purpose.upper()})")
    log_kv("num_txt_batches", len(txt_paths))
    log_list_preview("txt batches", [Path(p).name for p in txt_paths])

    for txt_path in txt_paths:
        caps_path, was_generated_now = getCaps(
            txt_path=txt_path,
            pattern_type=pattern_type,
            metal_layer_number=metal_layer_number,
            caps_mode=caps_mode,
        )
        X, Y = load_batch_XY(txt_path, caps_path, pattern_type)
        X_all.append(X)
        Y_all.append(Y)
        resolved_caps_paths.append(caps_path)
        if was_generated_now:
            generated_now_count += 1

    X_all = np.concatenate(X_all, axis=0)
    Y_all = np.concatenate(Y_all, axis=0)
    log_kv("concatenated X shape", tuple(X_all.shape))
    log_kv("concatenated Y shape", tuple(Y_all.shape))
    log_kv("generated caps in this load", generated_now_count)
    return X_all, Y_all, resolved_caps_paths, generated_now_count
