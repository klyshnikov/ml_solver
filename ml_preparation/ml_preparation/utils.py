import os
from pathlib import Path

import numpy as np
import torch

from .config import Settings


def set_global_seed(seed: int = 1) -> None:
    np.random.seed(seed)
    torch.manual_seed(seed)
    if torch.cuda.is_available():
        torch.cuda.manual_seed_all(seed)


def ensure_dir(path: str | os.PathLike) -> None:
    Path(path).mkdir(parents=True, exist_ok=True)


def batch_id_from_path(path: str | os.PathLike) -> str:
    return Path(path).stem


def batch_index_from_path(path: str | os.PathLike) -> int:
    stem = batch_id_from_path(path)
    digits = "".join(ch for ch in stem if ch.isdigit())
    if digits == "":
        raise ValueError(f"Cannot parse batch index from path: {path}")
    return int(digits)


def list_txt_batches(txt_folder: str | os.PathLike, pattern: str | None = None) -> list[str]:
    pattern = pattern or Settings.TXT_GLOB
    paths = sorted(Path(txt_folder).glob(pattern), key=lambda p: batch_index_from_path(p))
    return [str(p) for p in paths]


def default_device() -> torch.device:
    if Settings.DEVICE == "cuda" and torch.cuda.is_available():
        return torch.device("cuda")
    return torch.device("cpu")
