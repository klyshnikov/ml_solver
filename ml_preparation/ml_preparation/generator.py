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

    def start_with_corners(self) -> np.ndarray:
        v_idx = _vertex_indices(self.d, self.m)
        self.min_dist2 = _init_min_dist2_to_vertices(self.codes, self.diff2)
        self.available_mask[:] = True
        self.available_mask[v_idx] = False
        self.min_dist2[v_idx] = -1.0
        self.started = True
        return self._points_from_indices(v_idx)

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

    gen = DiscreteMixedBatchGenerator(d=d, levels=levels, seed=seed)

    X_corners = gen.start_with_corners()
    corners_count = len(X_corners)
    log_kv("corners_count", corners_count)

    need_more = int(first_batch_size) - corners_count
    if need_more < 0:
        raise ValueError(f"first_batch_size must be >= 2^d ({corners_count}).")

    if need_more == 0:
        X_batch1 = X_corners
    else:
        X_extra = gen.propose_batch(need_more, rng=rng, shuffle_candidates=True)
        X_batch1 = np.vstack([X_corners, X_extra])

    path1 = os.path.join(out_dir, "batch_001.txt")
    np.savetxt(path1, X_batch1, fmt="%.8f", delimiter=" ")
    log_line(f"[txt] saved {path1} ({len(X_batch1)} points)")

    for b in range(2, int(n_batches) + 1):
        X_new = gen.propose_batch(int(next_batch_size), rng=rng, shuffle_candidates=True)

        if len(X_new) == 0:
            log_line("[txt] no candidates left in the discrete pool")
            break

        path = os.path.join(out_dir, f"batch_{b:03d}.txt")
        np.savetxt(path, X_new, fmt="%.8f", delimiter=" ")
        log_line(f"[txt] saved {path} ({len(X_new)} points)")

    total_files = len(list(Path(out_dir).glob("batch_*.txt")))
    log_kv("total txt files in out_dir after generation", total_files)
    return None
