from ml_preparation import PATTERN_CONFIG, PatternType, Settings, prepareModels

Settings.ICT_PATH = "HCMOS10LP_rctyp.ict"

Settings.MODELS_FOLDER = "/home/mikhail-klyshnikov/development/ext/src/ml_preparation/models"

avaliable_patterns = [PatternType.Pattern1Wire,
                       PatternType.Pattern2WireLeft,
                        PatternType.Pattern2WireRight, 
                        PatternType.Pattern3Wire, 
                        PatternType.Pattern4WireLeft,
                        PatternType.Pattern4WireRight,
                        PatternType.Pattern5Wire]

prepareModels(avaliable_patterns)
