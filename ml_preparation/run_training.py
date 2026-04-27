from ml_preparation import PATTERN_CONFIG, PatternType, Settings, prepareModels


# ------------------------------------------------------------
# ГЛАВНЫЕ НАСТРОЙКИ ЗАПУСКА
# ------------------------------------------------------------

Settings.ICT_PATH = "90nm_HCMOS10.ict"

# Корневая папка для сохранения моделей.
# Итоговая структура будет такой:
#   /home/.../models/1wire/metal_1_1wire.pt
#   /home/.../models/2wire_right/metal_1_2wire_right.pt
#   /home/.../models/3wire/metal_1_3wire.pt
Settings.MODELS_FOLDER = "/home/mikhail-klyshnikov/development/ext/src/ml_solver/models"

# По умолчанию у всех паттернов model_type="torch".
# CatBoost уже подключён и установлен, но не используется, пока ты явно не поменяешь model_type.
#
# Пример, если когда-нибудь захочешь проверить CatBoost:
# PATTERN_CONFIG[PatternType.Pattern3Wire]["model_type"] = "catboost"


# ------------------------------------------------------------
# МЕНЯТЬ ОБЫЧНО НУЖНО ТОЛЬКО ЭТО
# ------------------------------------------------------------

avaliable_patterns = [PatternType.Pattern2WireRight, PatternType.Pattern3Wire]

prepareModels(avaliable_patterns)
