import copy
from enum import Enum

class PatternType(Enum):
    Pattern1Wire = 1
    Pattern2WireLeft = 2
    Pattern2WireRight = 3
    Pattern3Wire = 4
    Pattern4WireLeft = 5
    Pattern4WireRight = 6
    Pattern5Wire = 7

class Settings:
    TXT_FOLDER = "batches"
    CAPS_FOLDER = "caps"
    MODELS_FOLDER = "models"

    DEFAULT_PATTERN_TYPE = PatternType.Pattern3Wire
    DEFAULT_METAL_LAYER_NUMBER = 3

    DEFAULT_MODEL_TYPE = "torch"
    SUPPORTED_MODEL_TYPES = ("torch", "catboost")

    TXT_MODE = "generate"
    RESET_TXT_FOLDER_ON_GENERATE = False

    TXT_GENERATION_DEFAULTS = {
        "n_batches": 3,
        "levels": [0.0, 1/7, 2/7, 3/7, 4/7, 5/7, 6/7, 1.0],
        "first_batch_size": 2,
        "next_batch_size": 77,
        "seed": 1,
        "start_with_corners": True,

        "jitter": True,
        "jitter_scale": 0.05,
        "jitter_abs": None,
        "jitter_seed": None,
        "jitter_decimals": 8,
    }

    TXT_GENERATION_OVERRIDES = {}

    PATTERN_TXT_GENERATION_OVERRIDES = {
        PatternType.Pattern1Wire: {
            "n_batches": 5,
            "first_batch_size": 2,
            "next_batch_size": 5,
        },
        PatternType.Pattern2WireLeft: {
            "n_batches": 5,
            "first_batch_size": 8,
            "next_batch_size": 100,
        },
        PatternType.Pattern2WireRight: {
            "n_batches": 5,
            "first_batch_size": 8,
            "next_batch_size": 100,
        },
        PatternType.Pattern3Wire: {
            "n_batches": 10,
            "first_batch_size": 32,
            "next_batch_size": 200,
        },
        PatternType.Pattern4WireLeft: {
            "n_batches": 10,
            "first_batch_size": 128,
            "next_batch_size": 200,
        },
        PatternType.Pattern4WireRight: {
            "n_batches": 10,
            "first_batch_size": 128,
            "next_batch_size": 200,
        },
        PatternType.Pattern5Wire: {
            "n_batches": 10,
            "first_batch_size": 512,
            "next_batch_size": 200,
        },
    }

    CAPS_MODE = "generate_cpp"

    CPP_SOLVER_BIN = None
    CPP_SOLVER_TIMEOUT_SEC = 600
    CPP_SOLVER_EXTRA_ARGS = []

    TXT_GLOB = "batch_*.txt"

    BATCH_SIZE = 32
    NUM_EPOCHS = 100
    LEARNING_RATE = 5e-4
    WEIGHT_DECAY = 0.0

    INNER_EARLY_STOP_PATIENCE = 80
    INNER_EARLY_STOP_MIN_DELTA = 1e-6

    OUTER_STOP_WINDOW = 3
    OUTER_GAP_TOL_PCT = 2.0
    OUTER_CHANGE_TOL_PCT = 0.25

    CATBOOST_ITERATIONS = 15000
    CATBOOST_LEARNING_RATE = 0.01
    CATBOOST_DEPTH = 4
    CATBOOST_L2_LEAF_REG = 10
    CATBOOST_BAGGING_TEMPERATURE = 0.4
    CATBOOST_EARLY_STOPPING_ROUNDS = 200
    CATBOOST_VERBOSE = 100

    CAPS_LIMIT_MODE = "generated"

    VERBOSE = True
    EPOCH_LOG_EVERY = 100
    SHOW_CPP_SOLVER_STDOUT = True
    SHOW_CPP_SOLVER_STDERR = True

    ICT_PATH = "90nm_HCMOS10.ict"

    RANDOM_SEED = 1
    DEVICE = "cpu"


PATTERN_CONFIG = {
    PatternType.Pattern1Wire: {
        "features_count": 1,
        "target_count": 2,
        "generator_d": 1,
        "model_hidden_dim": 128,
        "name": "1wire",
        "max_caps_files_per_model": None,
        "model_type": "torch",
    },
    PatternType.Pattern2WireLeft: {
        "features_count": 3,
        "target_count": 3,
        "generator_d": 3,
        "model_hidden_dim": 128,
        "name": "2wire_left",
        "max_caps_files_per_model": None,
        "model_type": "torch",
    },
    PatternType.Pattern2WireRight: {
        "features_count": 3,
        "target_count": 3,
        "generator_d": 3,
        "model_hidden_dim": 128,
        "name": "2wire_right",
        "max_caps_files_per_model": None,
        "model_type": "torch",
    },
    PatternType.Pattern3Wire: {
        "features_count": 5,
        "target_count": 4,
        "generator_d": 5,
        "model_hidden_dim": 128,
        "name": "3wire",
        "max_caps_files_per_model": None,
        "model_type": "torch",
    },
    PatternType.Pattern4WireLeft: {
        "features_count": 7,
        "target_count": 5,
        "generator_d": 7,
        "model_hidden_dim": 256,
        "name": "4wire_left",
        "max_caps_files_per_model": None,
        "model_type": "torch",
    },
    PatternType.Pattern4WireRight: {
        "features_count": 7,
        "target_count": 5,
        "generator_d": 7,
        "model_hidden_dim": 256,
        "name": "4wire_right",
        "max_caps_files_per_model": None,
        "model_type": "torch",
    },
    PatternType.Pattern5Wire: {
        "features_count": 9,
        "target_count": 6,
        "generator_d": 9,
        "model_hidden_dim": 256,
        "name": "5wire",
        "max_caps_files_per_model": None,
        "model_type": "torch",
    },
}

PATTERN_CONFIG[PatternType.Pattern3Wire]["max_caps_files_per_model"] = 6
PATTERN_CONFIG[PatternType.Pattern5Wire]["max_caps_files_per_model"] = 10


def normalize_model_type(model_type: str) -> str:
    model_type = str(model_type).strip().lower()
    if model_type not in Settings.SUPPORTED_MODEL_TYPES:
        raise ValueError(
            f"Unsupported model_type={model_type!r}. "
            f"Allowed values: {Settings.SUPPORTED_MODEL_TYPES}"
        )
    return model_type


def get_pattern_config(pattern_type: PatternType) -> dict:
    if pattern_type not in PATTERN_CONFIG:
        raise ValueError(f"Unsupported pattern type: {pattern_type}")
    return PATTERN_CONFIG[pattern_type]

def get_txt_generation_config(pattern_type: PatternType | None = None, extra_overrides: dict | None = None) -> dict:
    gen_cfg = copy.deepcopy(Settings.TXT_GENERATION_DEFAULTS)

    global_overrides = getattr(Settings, "TXT_GENERATION_OVERRIDES", {}) or {}
    gen_cfg.update(copy.deepcopy(global_overrides))

    if pattern_type is not None:
        pattern_overrides_map = getattr(Settings, "PATTERN_TXT_GENERATION_OVERRIDES", {}) or {}
        pattern_overrides = pattern_overrides_map.get(pattern_type, {}) or {}
        gen_cfg.update(copy.deepcopy(pattern_overrides))

    if extra_overrides:
        gen_cfg.update(copy.deepcopy(extra_overrides))

    return gen_cfg



def get_pattern_model_type(pattern_type: PatternType) -> str:
    cfg = get_pattern_config(pattern_type)
    return normalize_model_type(cfg.get("model_type", Settings.DEFAULT_MODEL_TYPE))


def pattern_to_name(pattern_type: PatternType) -> str:
    return get_pattern_config(pattern_type)["name"]


def log_enabled() -> bool:
    return bool(Settings.VERBOSE)


def log_line(message: str = "") -> None:
    if log_enabled():
        print(message)


def log_header(title: str) -> None:
    if log_enabled():
        print("\n" + "=" * 90)
        print(title)
        print("=" * 90)


def log_subheader(title: str) -> None:
    if log_enabled():
        print("\n" + "-" * 70)
        print(title)
        print("-" * 70)


def log_kv(key: str, value) -> None:
    if log_enabled():
        print(f"{key}: {value}")


def log_list_preview(title: str, values, max_items: int = 8) -> None:
    if not log_enabled():
        return
    values = list(values)
    preview = values[:max_items]
    suffix = "" if len(values) <= max_items else f" ... (+{len(values) - max_items} more)"
    print(f"{title}: {preview}{suffix}")
