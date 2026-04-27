# ml_preparation as Python files

Это разложенная по файлам версия ноутбука обучения моделей.

## Установка окружения

```bash
cd /home/mikhail-klyshnikov/development/ext/src/ml_preparation
deactivate 2>/dev/null || true
rm -rf .venv
python3.12 -m venv .venv
source .venv/bin/activate
python -m pip install --upgrade pip setuptools wheel
python -m pip install jupyter ipykernel numpy matplotlib catboost
python -m pip install torch torchvision torchaudio
```

Или:

```bash
bash install_env.sh
```

## Запуск обучения

Из папки `src/ml_preparation`:

```bash
source .venv/bin/activate
python run_training.py
```

Главный файл для запуска:

```python
avaliable_patterns = [PatternType.Pattern2WireRight, PatternType.Pattern3Wire]
prepareModels(avaliable_patterns)
```

Эти строки лежат в `run_training.py`.

## Где что лежит

```text
run_training.py                  # файл, который ты обычно запускаешь и редактируешь
ml_preparation/
  config.py                      # PatternType, Settings, PATTERN_CONFIG, логи
  prepare.py                     # prepareModels(...) и настройки батчей по паттернам
  training.py                    # train_model(...), torch/catboost обучение, экспорт моделей
  data.py                        # txt/caps, вызов C++ solver, загрузка X/Y
  generator.py                   # генерация txt батчей
  models.py                      # SimpleNet и ScaledModel
  scalers.py                     # StandardScalerTorch
  stop_criteria.py               # критерии остановки
  utils.py                       # мелкие утилиты
```

## CatBoost

CatBoost установлен и импортируется наравне с остальными зависимостями.  
Но по умолчанию все паттерны обучаются через Torch:

```python
"model_type": "torch"
```

Чтобы включить CatBoost для одного паттерна, можно в `run_training.py` добавить:

```python
PATTERN_CONFIG[PatternType.Pattern3Wire]["model_type"] = "catboost"
```

Тогда модель сохранится как `.cbm`, а не `.pt`. Текущий C++ inference через LibTorch ожидает `.pt`, поэтому для production-инференса CatBoost потребует отдельную C++-ветку.
