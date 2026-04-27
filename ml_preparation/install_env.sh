#!/usr/bin/env bash
set -e

cd /home/mikhail-klyshnikov/development/ext/src/ml_preparation

deactivate 2>/dev/null || true
rm -rf .venv

python3.12 -m venv .venv
source .venv/bin/activate

python -m pip install --upgrade pip setuptools wheel
python -m pip install jupyter ipykernel numpy matplotlib catboost
python -m pip install torch torchvision torchaudio
