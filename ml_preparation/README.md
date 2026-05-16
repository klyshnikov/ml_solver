# ml_preparation as Python files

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

## CatBoost

CatBoost установлен и импортируется наравне с остальными зависимостями.  
Но по умолчанию все паттерны обучаются через Torch:

```python
"model_type": "torch"
```