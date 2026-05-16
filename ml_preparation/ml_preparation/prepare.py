import subprocess
from pathlib import Path

from .config import PatternType, Settings, log_header, log_kv
from .training import train_model


def get_layer_count_from_cpp() -> int:
    subprocess.run(
        ["./../../build/bin/ml_preparation", Settings.ICT_PATH, "layers.txt"],
        check=True,
    )
    return int(Path("layers.txt").read_text(encoding="utf-8").strip())


def configure_pattern_for_training(pattern: PatternType, layer_number: int) -> None:
    if pattern not in PatternType:
        raise ValueError(f"Unsupported pattern type: {pattern}")

    Settings.DEFAULT_PATTERN_TYPE = pattern
    Settings.DEFAULT_METAL_LAYER_NUMBER = layer_number


def prepareModels(avaliable_patterns):
    layer_count = get_layer_count_from_cpp()

    log_header("ПОДГОТОВКА МОДЕЛЕЙ")
    log_kv("layer_count", layer_count)
    log_kv("avaliable_patterns", avaliable_patterns)

    results = []

    for layer_number in range(1, layer_count + 1):
        for pattern in avaliable_patterns:
            configure_pattern_for_training(pattern, layer_number)
            result = train_model()
            results.append(result)

    return results
