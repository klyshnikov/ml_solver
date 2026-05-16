import itertools
import os
from pathlib import Path

import numpy as np

from .config import log_kv, log_line, log_subheader


def _all_codes_base_m(d: int, m: int) -> np.ndarray:
    N = m ** d
    idx = np.arange(N, dtype=np.uint64)
    codes = np.empty((N, d), dtype=np.uint8)
    for j in range(d - 1, -1, -1):
        idx, rem = np.divmod(idx, m)
        codes[:, j] = rem.astype(np.uint8)
    return codes


def _vertex_indices(d: int, m: int) -> np.ndarray:
    bits = np.array(list(itertools.product([0, 1], repeat=d)), dtype=np.int8)
    digits = (bits * (m - 1)).astype(np.int64)
    powers = m ** np.arange(d - 1, -1, -1, dtype=np.int64)
    return (digits * powers).sum(axis=1).astype(np.int64)


def _min_positive_step(levels: np.ndarray) -> float:
    levels = np.asarray(levels, dtype=np.float64)
    diffs = np.diff(np.unique(levels))
    positive = diffs[diffs > 0]
    if len(positive) == 0:
        return 1.0
    return float(positive.min())


def apply_jitter(
    X: np.ndarray,
    levels: np.ndarray,
    rng: np.random.Generator,
    jitter: bool = False,
    jitter_scale: float = 0.0,
    jitter_abs: float | None = None,
    decimals: int | None = 8,
) -> np.ndarray:
    X = np.asarray(X, dtype=np.float64)
    if not jitter:
        return X.copy()

    if jitter_abs is not None:
        radius = float(jitter_abs)
    else:
        radius = float(jitter_scale) * _min_positive_step(np.asarray(levels, dtype=np.float64))

    if radius <= 0.0:
        return X.copy()

    low = np.maximum(-radius, -X)
    high = np.minimum(radius, 1.0 - X)
    noise = rng.uniform(low=low, high=high, size=X.shape)
    out = X + noise

    out = np.minimum(np.maximum(out, 0.0), 1.0)

    if decimals is not None:
        out = np.round(out, int(decimals))

    return out


def _init_min_dist2_to_vertices(codes: np.ndarray, diff2: np.ndarray) -> np.ndarray:
    N, d = codes.shape
    m = diff2.shape[0]
    out = np.zeros((N,), dtype=np.float32)
    for j in range(d):
        cj = codes[:, j].astype(np.int64)
        out += np.minimum(diff2[cj, 0], diff2[cj, m - 1]).astype(np.float32)
    return out


class DiscreteMixedBatchGenerator:
    def __init__(self, d=5, levels=None, seed=0):
        self.d = int(d)
        lv = levels if levels is not None else [0.0, 1 / 9, 1 / 3, 1.0]
        self.levels = np.array(lv, dtype=np.float32)
        self.levels = np.unique(self.levels)
        self.levels.sort()

        if not np.isclose(self.levels[0], 0.0, atol=1e-7):
            raise ValueError(f"levels must include 0.0 (min). got min={float(self.levels[0])}")
        if not np.isclose(self.levels[-1], 1.0, atol=1e-7):
            raise ValueError(f"levels must include 1.0 (max). got max={float(self.levels[-1])}")

        self.m = int(len(self.levels))
        self.codes = _all_codes_base_m(self.d, self.m)
        self.N = int(self.codes.shape[0])

        pos = np.arange(self.m, dtype=np.float32)
        self.diff2 = (pos[:, None] - pos[None, :]) ** 2

        self.rng = np.random.default_rng(seed)
        self.started = False
        self.available_mask = np.ones((self.N,), dtype=bool)
        self.min_dist2 = np.full((self.N,), np.inf, dtype=np.float32)

    def corners(self) -> np.ndarray:
        return np.array(list(itertools.product([0.0, 1.0], repeat=self.d)), dtype=np.float64)

    def _points_from_indices(self, idx: np.ndarray) -> np.ndarray:
        idx = np.asarray(idx, dtype=np.int64)
        return self.levels[self.codes[idx]].astype(np.float64)

    def _choose_spread_indices(
        self,
        candidate_idx: np.ndarray,
        n_take: int,
        rng: np.random.Generator | None = None,
    ) -> np.ndarray:
        candidate_idx = np.asarray(candidate_idx, dtype=np.int64)
        n_take = int(n_take)

        if n_take <= 0:
            return np.empty((0,), dtype=np.int64)
        if n_take >= len(candidate_idx):
            return candidate_idx.copy()

        if rng is None:
            rng = self.rng

        selected = [int(candidate_idx[0])]
        remaining = candidate_idx[1:].copy()
        min_d2 = self._dist2_to_code_subset(self.codes[selected[0]], remaining).astype(np.float64)

        while len(selected) < n_take and len(remaining) > 0:
            noise = rng.random(len(remaining)) * 1e-12
            local = int(np.argmax(min_d2 + noise))
            chosen = int(remaining[local])
            selected.append(chosen)

            remaining = np.delete(remaining, local)
            min_d2 = np.delete(min_d2, local)
            if len(remaining) == 0:
                break

            d2_new = self._dist2_to_code_subset(self.codes[chosen], remaining).astype(np.float64)
            min_d2 = np.minimum(min_d2, d2_new)

        return np.array(selected, dtype=np.int64)

    def start_with_indices(self, idx: np.ndarray) -> np.ndarray:
        idx = np.asarray(idx, dtype=np.int64)
        idx = np.unique(idx)

        self.available_mask[:] = True
        self.min_dist2 = np.full((self.N,), np.inf, dtype=np.float32)
        self.started = True

        for new_idx in idx:
            if new_idx < 0 or new_idx >= self.N:
                raise ValueError(f"Initial point index is out of range: {new_idx}")
            if not self.available_mask[int(new_idx)]:
                continue
            avail_idx = np.flatnonzero(self.available_mask)
            self._update_min_dist2_with_new_index(int(new_idx), avail_idx)

        return self._points_from_indices(idx)

    def start_with_corners(
        self,
        max_points: int | None = None,
        rng: np.random.Generator | None = None,
    ) -> np.ndarray:
        v_idx = _vertex_indices(self.d, self.m)
        if max_points is not None:
            v_idx = self._choose_spread_indices(v_idx, int(max_points), rng=rng)
        return self.start_with_indices(v_idx)

    def _dist2_to_code_subset(self, code: np.ndarray, idxs: np.ndarray) -> np.ndarray:
        idxs = np.asarray(idxs, dtype=np.int64)
        code = np.asarray(code, dtype=np.uint8)
        dist2 = np.zeros((len(idxs),), dtype=np.float32)
        for j in range(self.d):
            dist2 += self.diff2[self.codes[idxs, j], int(code[j])].astype(np.float32)
        return dist2

    def _update_min_dist2_with_new_index(self, new_idx: int, avail_idx: np.ndarray) -> None:
        new_code = self.codes[new_idx]
        if len(avail_idx) > 0:
            d2 = self._dist2_to_code_subset(new_code, avail_idx)
            cur = self.min_dist2[avail_idx]
            self.min_dist2[avail_idx] = np.minimum(cur, d2)
        self.available_mask[new_idx] = False
        self.min_dist2[new_idx] = -1.0

    def propose_batch(
        self,
        batch_size: int,
        rng: np.random.Generator | None = None,
        shuffle_candidates: bool = True,
    ) -> np.ndarray:
        batch_size = int(batch_size)
        if batch_size <= 0:
            return np.empty((0, self.d), dtype=np.float64)

        if not self.started:
            raise RuntimeError("Call start_with_corners() before propose_batch().")

        if rng is None:
            rng = self.rng

        avail_idx = np.flatnonzero(self.available_mask)
        if len(avail_idx) == 0:
            return np.empty((0, self.d), dtype=np.float64)

        noise = rng.random(len(avail_idx)) * (1e-12 if shuffle_candidates else 0.0)

        chosen_idx = []
        n_take = min(batch_size, len(avail_idx))

        for _ in range(n_take):
            dist2 = self.min_dist2[avail_idx].astype(np.float64)
            maxd = float(dist2.max()) if len(dist2) else 0.0
            dist_score = dist2 / (maxd + 1e-12) if maxd > 0.0 else np.zeros_like(dist2)

            score = dist_score + noise
            local = int(np.argmax(score))
            new_global = int(avail_idx[local])
            chosen_idx.append(new_global)

            last = len(avail_idx) - 1
            if local != last:
                avail_idx[local] = avail_idx[last]
                noise[local] = noise[last]
            avail_idx = avail_idx[:-1]
            noise = noise[:-1]

            self._update_min_dist2_with_new_index(new_global, avail_idx)

            if len(avail_idx) == 0:
                break

        return self._points_from_indices(np.array(chosen_idx, dtype=np.int64))


def generate_and_save(
    out_dir="batches",
    n_batches=6,
    d=5,
    levels=None,
    first_batch_size=60,
    next_batch_size=30,
    seed=1,
    start_with_corners=True,
    jitter=False,
    jitter_scale=0.0,
    jitter_abs=None,
    jitter_seed=None,
    jitter_decimals=8,
):
    os.makedirs(out_dir, exist_ok=True)
    rng = np.random.default_rng(seed)

    log_subheader("ГЕНЕРАЦИЯ TXT БАТЧЕЙ")
    log_kv("out_dir", out_dir)
    log_kv("n_batches", n_batches)
    log_kv("d", d)
    log_kv("levels", levels if levels is not None else [0.0, 1 / 9, 1 / 3, 1.0])
    log_kv("first_batch_size", first_batch_size)
    log_kv("next_batch_size", next_batch_size)
    log_kv("seed", seed)
    log_kv("start_with_corners", start_with_corners)
    log_kv("jitter", jitter)
    log_kv("jitter_scale", jitter_scale)
    log_kv("jitter_abs", jitter_abs)
    log_kv("jitter_seed", jitter_seed)
    log_kv("jitter_decimals", jitter_decimals)

    first_batch_size = int(first_batch_size)
    next_batch_size = int(next_batch_size)
    n_batches = int(n_batches)

    if n_batches < 1:
        raise ValueError(f"n_batches must be >= 1, got {n_batches}")
    if first_batch_size < 1:
        raise ValueError(f"first_batch_size must be >= 1, got {first_batch_size}")
    if next_batch_size < 1 and n_batches > 1:
        raise ValueError(f"next_batch_size must be >= 1 when n_batches > 1, got {next_batch_size}")

    gen = DiscreteMixedBatchGenerator(d=d, levels=levels, seed=seed)
    jitter_rng = rng if jitter_seed is None else np.random.default_rng(jitter_seed)

    if start_with_corners:
        full_corners_count = 2 ** int(d)
        initial_count = min(first_batch_size, full_corners_count)
        X_initial = gen.start_with_corners(max_points=initial_count, rng=rng)
        log_kv("full_corners_count", full_corners_count)
        log_kv("used_corners_in_first_batch", len(X_initial))
        if first_batch_size < full_corners_count:
            log_line(
                f"[txt] first_batch_size={first_batch_size} < 2^d={full_corners_count}; "
                "using only a spread subset of corners"
            )
    else:
        X_initial = gen.start_with_indices(np.array([0], dtype=np.int64))
        log_kv("used_corners_in_first_batch", 0)

    need_more = first_batch_size - len(X_initial)

    if need_more == 0:
        X_batch1 = X_initial
    else:
        X_extra = gen.propose_batch(need_more, rng=rng, shuffle_candidates=True)
        X_batch1 = np.vstack([X_initial, X_extra])

    X_batch1_to_save = apply_jitter(
        X_batch1,
        levels=gen.levels,
        rng=jitter_rng,
        jitter=jitter,
        jitter_scale=jitter_scale,
        jitter_abs=jitter_abs,
        decimals=jitter_decimals,
    )

    path1 = os.path.join(out_dir, "batch_001.txt")
    np.savetxt(path1, X_batch1_to_save, fmt="%.8f", delimiter=" ")
    log_line(f"[txt] saved {path1} ({len(X_batch1_to_save)} points)")

    for b in range(2, n_batches + 1):
        X_new = gen.propose_batch(next_batch_size, rng=rng, shuffle_candidates=True)

        if len(X_new) == 0:
            log_line("[txt] no candidates left in the discrete pool")
            break

        X_new_to_save = apply_jitter(
            X_new,
            levels=gen.levels,
            rng=jitter_rng,
            jitter=jitter,
            jitter_scale=jitter_scale,
            jitter_abs=jitter_abs,
            decimals=jitter_decimals,
        )

        path = os.path.join(out_dir, f"batch_{b:03d}.txt")
        np.savetxt(path, X_new_to_save, fmt="%.8f", delimiter=" ")
        log_line(f"[txt] saved {path} ({len(X_new_to_save)} points)")

    total_files = len(list(Path(out_dir).glob("batch_*.txt")))
    log_kv("total txt files in out_dir after generation", total_files)
    return None
