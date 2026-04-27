import numpy as np

from .config import Settings, get_pattern_config


def is_model_educated(
    train_loss_history,
    val_loss_history,
    window=None,
    gap_tol_pct=None,
    change_tol_pct=None,
):
    """
    Критерий остановки МЕЖДУ итерациями добавления батчей.

    Сейчас, как и в твоём ноутбуке, он отключён и всегда возвращает False.
    Если захочешь включить автоматическую остановку, убери первый return False.
    """
    return False

    window = Settings.OUTER_STOP_WINDOW if window is None else int(window)
    gap_tol_pct = Settings.OUTER_GAP_TOL_PCT if gap_tol_pct is None else float(gap_tol_pct)
    change_tol_pct = Settings.OUTER_CHANGE_TOL_PCT if change_tol_pct is None else float(change_tol_pct)

    if len(train_loss_history) < window or len(val_loss_history) < window:
        return False

    tr = np.asarray(train_loss_history[-window:], dtype=np.float64)
    va = np.asarray(val_loss_history[-window:], dtype=np.float64)

    gap = np.mean(np.abs(tr - va))
    train_change = np.max(tr) - np.min(tr)
    val_change = np.max(va) - np.min(va)

    return (gap <= gap_tol_pct) and (train_change <= change_tol_pct) and (val_change <= change_tol_pct)


def is_caps_limit_reached(pattern_type, generated_caps_count):
    """
    Критерий остановки по бюджету генерации .caps.
    Лимит задаётся отдельно для каждого паттерна в PATTERN_CONFIG.
    """
    cfg = get_pattern_config(pattern_type)
    max_caps_files = cfg.get("max_caps_files_per_model", None)

    if max_caps_files is None:
        return False

    return int(generated_caps_count) >= int(max_caps_files)
