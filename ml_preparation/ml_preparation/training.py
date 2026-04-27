import copy
import json
from pathlib import Path

import numpy as np
import torch
import torch.nn as nn
from catboost import CatBoostRegressor
from torch.utils.data import DataLoader, TensorDataset

from .config import (
    Settings,
    get_pattern_config,
    get_pattern_model_type,
    log_header,
    log_kv,
    log_line,
    log_list_preview,
    log_subheader,
)
from .data import (
    caps_mode_generates_files,
    count_missing_caps,
    get_caps_dir,
    get_txt_dir,
    load_many_batches,
    prepare_txt_batches,
)
from .models import ScaledModel, SimpleNet
from .scalers import StandardScalerTorch
from .stop_criteria import is_caps_limit_reached, is_model_educated
from .utils import default_device, ensure_dir, set_global_seed


def compute_loss_vector(y_pred, y_true, eps=1e-12):
    denom = torch.clamp(torch.abs(y_true), min=eps)
    return 100.0 * torch.abs(y_true - y_pred) / denom


def mean_percent_error(y_pred, y_true):
    return float(compute_loss_vector(y_pred, y_true).mean().item())


def train_one_stage(
    model,
    optimizer,
    X_train,
    y_train,
    X_val,
    y_val,
    device,
    num_epochs=None,
    stage_number=None,
):
    num_epochs = Settings.NUM_EPOCHS if num_epochs is None else int(num_epochs)

    stage_label = f"stage {stage_number}" if stage_number is not None else "stage"

    log_subheader(f"ОБУЧЕНИЕ {stage_label.upper()}")
    log_kv("device", device)
    log_kv("num_epochs", num_epochs)
    log_kv("train_shape", tuple(X_train.shape))
    log_kv("val_shape", tuple(X_val.shape))

    X_train_t = torch.tensor(X_train, dtype=torch.float32, device=device)
    y_train_t = torch.tensor(y_train, dtype=torch.float32, device=device)
    X_val_t = torch.tensor(X_val, dtype=torch.float32, device=device)
    y_val_t = torch.tensor(y_val, dtype=torch.float32, device=device)

    x_scaler = StandardScalerTorch().fit(X_train_t)
    y_scaler = StandardScalerTorch().fit(y_train_t)

    log_line("[scaler] fitted StandardScalerTorch on train split")
    log_kv("x_scaler mean shape", tuple(x_scaler.mean_.shape))
    log_kv("y_scaler mean shape", tuple(y_scaler.mean_.shape))

    X_train_scaled = x_scaler.transform(X_train_t)
    y_train_scaled = y_scaler.transform(y_train_t)
    X_val_scaled = x_scaler.transform(X_val_t)
    y_val_scaled = y_scaler.transform(y_val_t)

    train_dataset = TensorDataset(X_train_scaled, y_train_scaled)
    effective_batch_size = min(Settings.BATCH_SIZE, len(train_dataset))
    train_loader = DataLoader(
        train_dataset,
        batch_size=effective_batch_size,
        shuffle=True,
    )

    log_kv("effective_batch_size", effective_batch_size)
    log_kv("num_train_samples", len(train_dataset))
    log_kv("num_train_loader_batches", len(train_loader))

    criterion = nn.MSELoss()

    best_epoch = -1
    best_val_scaled_loss = float("inf")
    best_state = copy.deepcopy(model.state_dict())
    epochs_without_improvement = 0

    epoch_train_scaled_history = []
    epoch_val_scaled_history = []

    for epoch in range(num_epochs):
        model.train()
        batch_losses = []

        for X_batch, y_batch in train_loader:
            optimizer.zero_grad()
            pred = model(X_batch)
            loss = criterion(pred, y_batch)
            loss.backward()
            optimizer.step()
            batch_losses.append(float(loss.item()))

        model.eval()
        with torch.no_grad():
            train_scaled_loss = float(criterion(model(X_train_scaled), y_train_scaled).item())
            val_scaled_loss = float(criterion(model(X_val_scaled), y_val_scaled).item())

        epoch_train_scaled_history.append(train_scaled_loss)
        epoch_val_scaled_history.append(val_scaled_loss)

        improved = val_scaled_loss + Settings.INNER_EARLY_STOP_MIN_DELTA < best_val_scaled_loss
        if improved:
            best_val_scaled_loss = val_scaled_loss
            best_state = copy.deepcopy(model.state_dict())
            best_epoch = epoch
            epochs_without_improvement = 0
        else:
            epochs_without_improvement += 1

        should_log_epoch = (
            epoch == 0
            or improved
            or (epoch + 1) % max(1, int(Settings.EPOCH_LOG_EVERY)) == 0
            or epoch == num_epochs - 1
        )
        if should_log_epoch:
            mean_batch_loss = float(np.mean(batch_losses)) if batch_losses else float("nan")
            log_line(
                f"[{stage_label}] epoch {epoch + 1:04d}/{num_epochs} | "
                f"mean_batch_loss={mean_batch_loss:.6f} | "
                f"train_scaled={train_scaled_loss:.6f} | "
                f"val_scaled={val_scaled_loss:.6f} | "
                f"best_epoch={best_epoch + 1} | "
                f"epochs_without_improvement={epochs_without_improvement}"
            )

        # В ноутбуке inner early stopping был выключен. Оставляю так же.
        # if epochs_without_improvement >= Settings.INNER_EARLY_STOP_PATIENCE:
        #     log_line(
        #         f"[{stage_label}] inner early stopping triggered at epoch {epoch + 1} "
        #         f"(patience={Settings.INNER_EARLY_STOP_PATIENCE})"
        #     )
        #     break

    model.load_state_dict(best_state)
    model.eval()

    with torch.no_grad():
        train_pred = y_scaler.inverse_transform(model(X_train_scaled))
        val_pred = y_scaler.inverse_transform(model(X_val_scaled))

        train_metric = mean_percent_error(train_pred, y_train_t)
        val_metric = mean_percent_error(val_pred, y_val_t)

    stage_info = {
        "best_epoch": int(best_epoch + 1),
        "epochs_ran": int(len(epoch_train_scaled_history)),
        "best_val_scaled_loss": float(best_val_scaled_loss),
        "train_metric_pct": float(train_metric),
        "val_metric_pct": float(val_metric),
    }

    log_line(
        f"[{stage_label}] finished | "
        f"best_epoch={stage_info['best_epoch']} | "
        f"epochs_ran={stage_info['epochs_ran']} | "
        f"best_val_scaled_loss={stage_info['best_val_scaled_loss']:.6f} | "
        f"train_metric={stage_info['train_metric_pct']:.4f}% | "
        f"val_metric={stage_info['val_metric_pct']:.4f}%"
    )

    return model, x_scaler, y_scaler, stage_info


def export_model_pt(model, x_scaler, y_scaler, sample_input, save_path):
    wrapper = ScaledModel(model.cpu(), x_scaler, y_scaler).eval()
    sample_input = torch.tensor(sample_input[:1], dtype=torch.float32)
    traced = torch.jit.trace(wrapper, sample_input)
    traced.save(save_path)
    log_line(f"[export] saved traced torchscript model to {save_path}")
    return save_path


def mean_percent_error_np(y_pred, y_true, eps=1e-12):
    """
    Та же метрика, что и для torch-ветки, но для numpy/CatBoost:
    mean(100 * abs(y_true - y_pred) / max(abs(y_true), eps)).
    """
    y_pred = np.asarray(y_pred, dtype=float)
    y_true = np.asarray(y_true, dtype=float)

    if y_true.ndim == 2 and y_pred.ndim == 1:
        y_pred = y_pred.reshape(-1, 1)

    denom = np.maximum(np.abs(y_true), eps)
    return float(np.mean(100.0 * np.abs(y_true - y_pred) / denom))


def train_one_stage_catboost(
    X_train,
    y_train,
    X_val,
    y_val,
    stage_number=None,
):
    """
    CatBoost-ветка обучения.

    Она выбирается, если у паттерна указано:
        PATTERN_CONFIG[...]["model_type"] = "catboost"

    По умолчанию у всех паттернов стоит "torch".
    Для multi-target regression используется MultiRMSE.
    """
    stage_label = f"stage {stage_number}" if stage_number is not None else "stage"

    log_subheader(f"ОБУЧЕНИЕ CATBOOST {stage_label.upper()}")
    log_kv("train_shape", tuple(X_train.shape))
    log_kv("val_shape", tuple(X_val.shape))

    y_train_np = np.asarray(y_train, dtype=float)
    y_val_np = np.asarray(y_val, dtype=float)
    target_count = y_train_np.shape[1] if y_train_np.ndim == 2 else 1

    if target_count > 1:
        loss_function = "MultiRMSE"
        eval_metric = "MultiRMSE"
    else:
        loss_function = "RMSE"
        eval_metric = "RMSE"
        y_train_np = y_train_np.reshape(-1)
        y_val_np = y_val_np.reshape(-1)

    model = CatBoostRegressor(
        loss_function=loss_function,
        eval_metric=eval_metric,
        iterations=Settings.CATBOOST_ITERATIONS,
        learning_rate=Settings.CATBOOST_LEARNING_RATE,
        depth=Settings.CATBOOST_DEPTH,
        l2_leaf_reg=Settings.CATBOOST_L2_LEAF_REG,
        bagging_temperature=Settings.CATBOOST_BAGGING_TEMPERATURE,
        random_seed=Settings.RANDOM_SEED,
        verbose=Settings.CATBOOST_VERBOSE,
    )

    model.fit(
        X_train,
        y_train_np,
        eval_set=(X_val, y_val_np),
        use_best_model=True,
        early_stopping_rounds=Settings.CATBOOST_EARLY_STOPPING_ROUNDS,
    )

    train_pred = model.predict(X_train)
    val_pred = model.predict(X_val)

    train_metric = mean_percent_error_np(train_pred, y_train)
    val_metric = mean_percent_error_np(val_pred, y_val)

    best_iteration = model.get_best_iteration()
    tree_count = getattr(model, "tree_count_", None)

    stage_info = {
        "model_type": "catboost",
        "best_epoch": int(best_iteration + 1) if best_iteration is not None else None,
        "epochs_ran": int(tree_count) if tree_count is not None else None,
        "best_val_scaled_loss": None,
        "train_metric_pct": float(train_metric),
        "val_metric_pct": float(val_metric),
        "catboost_loss_function": loss_function,
    }

    log_line(
        f"[{stage_label}] catboost finished | "
        f"trees={stage_info['epochs_ran']} | "
        f"best_iteration={stage_info['best_epoch']} | "
        f"train_metric={train_metric:.4f}% | "
        f"val_metric={val_metric:.4f}%"
    )

    return model, None, None, stage_info


def export_model_catboost(model, save_path):
    """
    Сохраняет CatBoost-модель в .cbm.

    Важно: .cbm не загружается через LibTorch. Для C++ inference понадобится отдельная
    CatBoost inference-ветка.
    """
    save_path = str(save_path)
    Path(save_path).parent.mkdir(parents=True, exist_ok=True)
    model.save_model(save_path)
    log_line(f"[export] saved catboost model to {save_path}")
    return save_path


def describe_current_setup(pattern_type=None, metal_layer_number=None):
    pattern_type = Settings.DEFAULT_PATTERN_TYPE if pattern_type is None else pattern_type
    metal_layer_number = Settings.DEFAULT_METAL_LAYER_NUMBER if metal_layer_number is None else metal_layer_number
    pattern_cfg = get_pattern_config(pattern_type)

    log_header("ТЕКУЩАЯ КОНФИГУРАЦИЯ ЗАПУСКА")
    log_kv("Pattern type", f"{pattern_type} ({pattern_cfg['name']})")
    log_kv("Metal layer", metal_layer_number)
    log_kv("TXT mode", Settings.TXT_MODE)
    log_kv("CAPS mode", Settings.CAPS_MODE)
    log_kv("TXT root folder", Settings.TXT_FOLDER)
    log_kv("Resolved TXT folder", str(get_txt_dir(metal_layer_number, pattern_type)))
    log_kv("CAPS root folder", Settings.CAPS_FOLDER)
    log_kv("Resolved CAPS folder", str(get_caps_dir(metal_layer_number, pattern_type)))
    log_kv("Models folder", Settings.MODELS_FOLDER)
    log_kv("Features count", pattern_cfg["features_count"])
    log_kv("Target count", pattern_cfg["target_count"])
    log_kv("Generator d", pattern_cfg["generator_d"])
    log_kv("Model hidden dim", pattern_cfg["model_hidden_dim"])
    log_kv("Model type", get_pattern_model_type(pattern_type))
    log_kv("Max caps files per model", pattern_cfg.get("max_caps_files_per_model"))
    log_kv("Batch size", Settings.BATCH_SIZE)
    log_kv("Num epochs", Settings.NUM_EPOCHS)
    log_kv("Learning rate", Settings.LEARNING_RATE)
    log_kv("Weight decay", Settings.WEIGHT_DECAY)
    log_kv("Inner early stop patience", Settings.INNER_EARLY_STOP_PATIENCE)
    log_kv("Inner early stop min delta", Settings.INNER_EARLY_STOP_MIN_DELTA)
    log_kv("Outer stop window", Settings.OUTER_STOP_WINDOW)
    log_kv("Outer gap tol pct", Settings.OUTER_GAP_TOL_PCT)
    log_kv("Outer change tol pct", Settings.OUTER_CHANGE_TOL_PCT)
    log_kv("Caps limit mode", Settings.CAPS_LIMIT_MODE)
    log_kv("Device", Settings.DEVICE)
    log_kv("Random seed", Settings.RANDOM_SEED)
    if Settings.TXT_MODE == "generate":
        effective_txt_kwargs = copy.deepcopy(Settings.TXT_GENERATION_DEFAULTS)
        effective_txt_kwargs.update(Settings.TXT_GENERATION_OVERRIDES)
        log_kv("TXT generation kwargs", effective_txt_kwargs)
    if Settings.CAPS_MODE == "generate_cpp":
        log_kv("CPP solver bin", Settings.CPP_SOLVER_BIN)
        log_kv("CPP solver timeout sec", Settings.CPP_SOLVER_TIMEOUT_SEC)
        log_kv("CPP solver extra args", Settings.CPP_SOLVER_EXTRA_ARGS)


def train_model(
    metal_layer_number=None,
    pattern_type=None,
    model_folder=None,
    txt_mode=None,
    caps_mode=None,
    txt_generation_kwargs=None,
):
    """
    Логика обучения:
    - train на первых k батчах;
    - val на (k+1)-м батче;
    - затем добавляем следующий батч и продолжаем обучение.

    Если аргументы не переданы, используются значения из Settings.
    """
    metal_layer_number = Settings.DEFAULT_METAL_LAYER_NUMBER if metal_layer_number is None else metal_layer_number
    pattern_type = Settings.DEFAULT_PATTERN_TYPE if pattern_type is None else pattern_type
    txt_mode = Settings.TXT_MODE if txt_mode is None else txt_mode
    caps_mode = Settings.CAPS_MODE if caps_mode is None else caps_mode
    model_folder = Settings.MODELS_FOLDER if model_folder is None else model_folder

    if txt_generation_kwargs is None:
        txt_generation_kwargs = copy.deepcopy(Settings.TXT_GENERATION_OVERRIDES)
    else:
        txt_generation_kwargs = copy.deepcopy(txt_generation_kwargs)

    set_global_seed(Settings.RANDOM_SEED)

    cfg = get_pattern_config(pattern_type)
    pattern_name = cfg["name"]
    txt_folder = get_txt_dir(metal_layer_number, pattern_type)
    max_caps_files = cfg.get("max_caps_files_per_model", None)
    model_type = get_pattern_model_type(pattern_type)

    if caps_mode_generates_files(caps_mode) and max_caps_files is not None:
        max_caps_files = int(max_caps_files)
        if max_caps_files < 2:
            raise ValueError(
                f"max_caps_files_per_model for {pattern_name} must be >= 2, got {max_caps_files}"
            )

    ensure_dir(txt_folder)
    ensure_dir(Settings.CAPS_FOLDER)
    ensure_dir(model_folder)

    describe_current_setup(pattern_type=pattern_type, metal_layer_number=metal_layer_number)
    log_kv("effective pattern type", f"{pattern_type} ({pattern_name})")
    log_kv("effective metal layer", metal_layer_number)
    log_kv("effective txt mode", txt_mode)
    log_kv("effective caps mode", caps_mode)
    log_kv("effective model type", model_type)
    log_kv("effective txt folder", txt_folder)
    log_kv("effective caps folder", str(get_caps_dir(metal_layer_number, pattern_type)))
    if txt_generation_kwargs:
        log_kv("effective txt generation overrides", txt_generation_kwargs)
    else:
        log_kv("effective txt generation overrides", "{}")

    txt_paths, txt_were_generated = prepare_txt_batches(
        pattern_type=pattern_type,
        metal_layer_number=metal_layer_number,
        txt_folder=txt_folder,
        txt_mode=txt_mode,
        generation_kwargs=txt_generation_kwargs,
    )

    device = None
    optimizer = None
    model = None

    if model_type == "torch":
        device = default_device()
        log_kv("resolved torch device", device)

        model = SimpleNet(
            feautures_count=cfg["features_count"],
            target_count=cfg["target_count"],
            hidden_dim=cfg["model_hidden_dim"],
        ).to(device)

        optimizer = torch.optim.Adam(
            model.parameters(),
            lr=Settings.LEARNING_RATE,
            weight_decay=Settings.WEIGHT_DECAY,
        )

        log_subheader("СОЗДАНИЕ TORCH-МОДЕЛИ И OPTIMIZER")
        log_kv("model class", type(model).__name__)
        log_kv("hidden_dim", cfg["model_hidden_dim"])
        log_kv("optimizer", "Adam")
        log_kv("learning_rate", Settings.LEARNING_RATE)
        log_kv("weight_decay", Settings.WEIGHT_DECAY)

    elif model_type == "catboost":
        log_subheader("СОЗДАНИЕ CATBOOST-МОДЕЛИ")
        log_kv("model class", "CatBoostRegressor")
        log_kv("iterations", Settings.CATBOOST_ITERATIONS)
        log_kv("learning_rate", Settings.CATBOOST_LEARNING_RATE)
        log_kv("depth", Settings.CATBOOST_DEPTH)
        log_kv("l2_leaf_reg", Settings.CATBOOST_L2_LEAF_REG)
        log_kv("bagging_temperature", Settings.CATBOOST_BAGGING_TEMPERATURE)
        log_kv("early_stopping_rounds", Settings.CATBOOST_EARLY_STOPPING_ROUNDS)
    else:
        raise ValueError(f"Unsupported model_type: {model_type}")

    train_loss_history = []
    val_loss_history = []
    stage_history = []

    best_outer_state = copy.deepcopy(model.state_dict()) if model_type == "torch" else None
    best_outer_model = None
    best_outer_x_scaler = None
    best_outer_y_scaler = None
    best_outer_metric = float("inf")
    best_stage_number = -1

    last_x_train = None
    stop_reason = None
    generated_caps_total = 0

    log_header("СТАРТ ВНЕШНЕГО ЦИКЛА ПО БАТЧАМ")
    log_kv("num_total_txt_batches", len(txt_paths))
    log_list_preview("all txt batches", [Path(p).name for p in txt_paths], max_items=20)

    for stage_idx in range(1, len(txt_paths)):
        train_txt_paths = txt_paths[:stage_idx]
        val_txt_path = txt_paths[stage_idx]

        log_header(f"OUTER STAGE {stage_idx}")
        log_kv("train_batches_count", len(train_txt_paths))
        log_kv("val_batches_count", 1)
        log_list_preview("train txt batches", [Path(p).name for p in train_txt_paths], max_items=20)
        log_kv("val txt batch", Path(val_txt_path).name)

        if caps_mode_generates_files(caps_mode) and is_caps_limit_reached(pattern_type, generated_caps_total):
            stop_reason = f"caps_limit_reached: {generated_caps_total}/{max_caps_files}"
            log_line(f"[stop] criterion reached before stage start: {stop_reason}")
            break

        if caps_mode_generates_files(caps_mode) and max_caps_files is not None:
            stage_txt_paths = train_txt_paths + [val_txt_path]
            missing_caps_before_stage = count_missing_caps(
                stage_txt_paths,
                pattern_type=pattern_type,
                metal_layer_number=metal_layer_number,
            )
            log_kv("generated_caps_total_before_stage", generated_caps_total)
            log_kv("missing_caps_before_stage", missing_caps_before_stage)
            log_kv("max_caps_files_per_model", max_caps_files)

            if generated_caps_total + missing_caps_before_stage > max_caps_files:
                stop_reason = (
                    "caps_limit_would_be_exceeded_before_stage: "
                    f"{generated_caps_total}+{missing_caps_before_stage}>{max_caps_files}"
                )
                log_line(f"[stop] criterion reached before stage start: {stop_reason}")
                break

        X_train, y_train, train_caps_paths, train_generated_now = load_many_batches(
            train_txt_paths,
            pattern_type,
            metal_layer_number=metal_layer_number,
            caps_mode=caps_mode,
            purpose="train",
        )
        X_val, y_val, val_caps_paths, val_generated_now = load_many_batches(
            [val_txt_path],
            pattern_type,
            metal_layer_number=metal_layer_number,
            caps_mode=caps_mode,
            purpose="val",
        )

        generated_caps_total += train_generated_now + val_generated_now
        log_kv("train_generated_now", train_generated_now)
        log_kv("val_generated_now", val_generated_now)
        log_kv("generated_caps_total_after_loading", generated_caps_total)

        if model_type == "torch":
            model, x_scaler, y_scaler, stage_info = train_one_stage(
                model=model,
                optimizer=optimizer,
                X_train=X_train,
                y_train=y_train,
                X_val=X_val,
                y_val=y_val,
                device=device,
                num_epochs=Settings.NUM_EPOCHS,
                stage_number=stage_idx,
            )
        elif model_type == "catboost":
            model, x_scaler, y_scaler, stage_info = train_one_stage_catboost(
                X_train=X_train,
                y_train=y_train,
                X_val=X_val,
                y_val=y_val,
                stage_number=stage_idx,
            )
        else:
            raise ValueError(f"Unsupported model_type: {model_type}")

        train_metric = stage_info["train_metric_pct"]
        val_metric = stage_info["val_metric_pct"]

        train_loss_history.append(train_metric)
        val_loss_history.append(val_metric)

        stage_record = {
            "stage": int(stage_idx),
            "train_batches": [Path(p).name for p in train_txt_paths],
            "val_batch": Path(val_txt_path).name,
            "train_caps": [Path(p).name for p in train_caps_paths],
            "val_caps": [Path(p).name for p in val_caps_paths],
            "generated_caps_this_stage": int(train_generated_now + val_generated_now),
            "generated_caps_total": int(generated_caps_total),
            "model_type": model_type,
            **stage_info,
        }
        stage_history.append(stage_record)

        log_subheader(f"ИТОГ STAGE {stage_idx}")
        log_kv("train_metric_pct", f"{train_metric:.4f}")
        log_kv("val_metric_pct", f"{val_metric:.4f}")
        log_kv("best_epoch_inside_stage", stage_info["best_epoch"])
        log_kv("epochs_ran_inside_stage", stage_info["epochs_ran"])
        log_kv("generated_caps_total", generated_caps_total)

        if val_metric < best_outer_metric:
            best_outer_metric = val_metric
            best_stage_number = stage_idx

            if model_type == "torch":
                best_outer_state = copy.deepcopy(model.state_dict())
                best_outer_x_scaler = copy.deepcopy(x_scaler)
                best_outer_y_scaler = copy.deepcopy(y_scaler)
            elif model_type == "catboost":
                best_outer_model = copy.deepcopy(model)

            log_line(
                f"[best] new best outer {model_type} model found at stage {stage_idx} "
                f"with val_metric={val_metric:.4f}%"
            )

        last_x_train = X_train

        educated = is_model_educated(train_loss_history, val_loss_history)
        log_kv("outer train history", [round(x, 4) for x in train_loss_history])
        log_kv("outer val history", [round(x, 4) for x in val_loss_history])
        log_kv("is_model_educated", educated)

        if educated:
            stop_reason = "educated"
            log_line("[stop] train/val are close and stable on recent outer stages")
            break

        if caps_mode_generates_files(caps_mode) and is_caps_limit_reached(pattern_type, generated_caps_total):
            stop_reason = f"caps_limit_reached: {generated_caps_total}/{max_caps_files}"
            log_line(f"[stop] criterion reached after stage: {stop_reason}")
            break

    if best_stage_number == -1:
        raise RuntimeError("Training did not complete any valid stage.")

    if model_type == "torch":
        if best_outer_x_scaler is None or best_outer_y_scaler is None:
            raise RuntimeError("Torch training finished without fitted scalers.")
        model.load_state_dict(best_outer_state)
        model = model.cpu().eval()
    elif model_type == "catboost":
        if best_outer_model is None:
            raise RuntimeError("CatBoost training finished without a saved best model.")
        model = best_outer_model

    pattern_model_folder = Path(model_folder) / pattern_name
    ensure_dir(pattern_model_folder)

    model_extension = "pt" if model_type == "torch" else "cbm"
    model_filename = f"metal_{metal_layer_number}_{pattern_name}.{model_extension}"
    model_path = str(pattern_model_folder / model_filename)

    log_header("СОХРАНЕНИЕ ЛУЧШЕЙ МОДЕЛИ")
    log_kv("model_type", model_type)
    log_kv("best_stage_number", best_stage_number)
    log_kv("best_val_metric_pct", f"{best_outer_metric:.4f}")
    log_kv("stop_reason", stop_reason)

    if model_type == "torch":
        export_model_pt(
            model=model,
            x_scaler=best_outer_x_scaler,
            y_scaler=best_outer_y_scaler,
            sample_input=last_x_train,
            save_path=model_path,
        )
    elif model_type == "catboost":
        export_model_catboost(
            model=model,
            save_path=model_path,
        )

    history_path = str(pattern_model_folder / f"metal_{metal_layer_number}_{pattern_name}_history.json")
    history_payload = {
        "metal_layer_number": metal_layer_number,
        "pattern_type": pattern_name,
        "model_type": model_type,
        "txt_mode": txt_mode,
        "txt_folder": str(txt_folder),
        "txt_were_generated": bool(txt_were_generated),
        "caps_mode": caps_mode,
        "caps_folder": str(get_caps_dir(metal_layer_number, pattern_type)),
        "caps_limit_mode": Settings.CAPS_LIMIT_MODE,
        "max_caps_files_per_model": max_caps_files,
        "generated_caps_total": int(generated_caps_total),
        "best_stage": best_stage_number,
        "best_val_metric_pct": best_outer_metric,
        "stop_reason": stop_reason,
        "train_loss_history": train_loss_history,
        "val_loss_history": val_loss_history,
        "stage_history": stage_history,
    }

    with open(history_path, "w", encoding="utf-8") as f:
        json.dump(history_payload, f, ensure_ascii=False, indent=2)

    log_kv("saved model path", model_path)
    log_kv("saved history path", history_path)

    result = {
        "model_path": model_path,
        "history_path": history_path,
        "best_stage": best_stage_number,
        "best_val_metric_pct": best_outer_metric,
        "stop_reason": stop_reason,
        "generated_caps_total": int(generated_caps_total),
        "train_loss_history": train_loss_history,
        "val_loss_history": val_loss_history,
        "stage_history": stage_history,
    }

    log_header("ФИНАЛЬНЫЙ РЕЗУЛЬТАТ")
    for k, v in result.items():
        if k == "stage_history":
            log_kv("stage_history_len", len(v))
        else:
            log_kv(k, v)

    return result
