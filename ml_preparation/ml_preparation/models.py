import torch.nn as nn


class SimpleNet(nn.Module):
    def __init__(self, feautures_count, target_count, hidden_dim=128):
        super().__init__()
        self.fc1 = nn.Linear(feautures_count, hidden_dim)
        self.fc2 = nn.Linear(hidden_dim, hidden_dim)
        self.fc3 = nn.Linear(hidden_dim, target_count)
        self.act = nn.SiLU()

    def forward(self, x):
        x = self.act(self.fc1(x))
        x = self.act(self.fc2(x))
        x = self.fc3(x)
        return x


class ScaledModel(nn.Module):
    """
    Обёртка для экспорта в .pt:
    внутри делает нормировку X и обратное преобразование Y.
    """
    def __init__(self, model, x_scaler, y_scaler):
        super().__init__()
        self.model = model

        self.register_buffer("x_mean", x_scaler.mean_.detach().clone())
        self.register_buffer("x_std", x_scaler.std_.detach().clone())
        self.register_buffer("y_mean", y_scaler.mean_.detach().clone())
        self.register_buffer("y_std", y_scaler.std_.detach().clone())

    def forward(self, x):
        x = (x - self.x_mean) / self.x_std
        y = self.model(x)
        y = y * self.y_std + self.y_mean
        return y
