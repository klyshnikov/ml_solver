import subprocess
from pathlib import Path

from .config import PatternType, Settings, log_header, log_kv
from .training import train_model


def get_layer_count_from_cpp() -> int:
    """
    Запускает внешний бинарник ml_preparation и читает число слоёв из layers.txt.
    Ожидается запуск из папки:
        /home/mikhail-klyshnikov/development/ext/src/ml_preparation
    """
    subprocess.run(
        ["./../../build/bin/ml_preparation", Settings.ICT_PATH, "layers.txt"],
        check=True,
    )
    return int(Path("layers.txt").read_text(encoding="utf-8").strip())


def configure_pattern_for_training(pattern: PatternType, layer_number: int) -> None:
    """
    Настройки генерации txt для конкретного паттерна.
    Это бывший большой if/elif из ноутбука, вынесенный в отдельную функцию.
    """
    Settings.DEFAULT_PATTERN_TYPE = pattern
    Settings.DEFAULT_METAL_LAYER_NUMBER = layer_number

    base = {
        "n_batches": 6,
        "levels": [0.0, 1 / 9, 1 / 3, 1.0],
        "next_batch_size": 5,
        "seed": 1,
    }

    if pattern == PatternType.Pattern1Wire:
        first_batch_size = 10
    elif pattern in (PatternType.Pattern2WireLeft, PatternType.Pattern2WireRight):
        first_batch_size = 20
    elif pattern == PatternType.Pattern3Wire:
        first_batch_size = 50
    elif pattern in (PatternType.Pattern4WireLeft, PatternType.Pattern4WireRight):
        first_batch_size = 128
    elif pattern == PatternType.Pattern5Wire:
        first_batch_size = 512
    else:
        raise ValueError(f"Unsupported pattern type: {pattern}")

    Settings.TXT_GENERATION_DEFAULTS = {
        **base,
        "first_batch_size": first_batch_size,
    }


def prepareModels(avaliable_patterns):
    """
    Обучает модели для всех слоёв и выбранных паттернов.

    Название аргумента оставил avaliable_patterns, как у тебя в ноутбуке,
    чтобы запуск выглядел привычно.
    """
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
