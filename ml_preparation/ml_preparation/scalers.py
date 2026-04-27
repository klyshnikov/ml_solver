import torch


class MinMaxScalerTorch:
    def __init__(self, eps=1e-12):
        self.eps = eps

    def fit(self, X):
        self.x_min = X.min(dim=0, keepdim=True).values
        x_max = X.max(dim=0, keepdim=True).values
        self.den = (x_max - self.x_min).clamp_min(self.eps)
        return self

    def transform(self, X):
        return (X - self.x_min) / self.den


class StandardScalerTorch:
    """
    Аналог sklearn StandardScaler для torch.Tensor.
    Fit только на train, потом transform на train/val/test.
    Нормирует ПО СТОЛБЦАМ: (x - mean) / std.
    """
    def __init__(self, eps: float = 1e-12, with_mean: bool = True, with_std: bool = True):
        self.eps = eps
        self.with_mean = with_mean
        self.with_std = with_std
        self.mean_ = None
        self.std_ = None

    def fit(self, X: torch.Tensor) -> "StandardScalerTorch":
        if X.ndim != 2:
            raise ValueError(f"Expected 2D tensor [N, D], got shape {tuple(X.shape)}")

        if self.with_mean:
            self.mean_ = X.mean(dim=0, keepdim=True)
        else:
            self.mean_ = torch.zeros((1, X.shape[1]), device=X.device, dtype=X.dtype)

        if self.with_std:
            self.std_ = X.std(dim=0, keepdim=True, unbiased=False).clamp_min(self.eps)
        else:
            self.std_ = torch.ones((1, X.shape[1]), device=X.device, dtype=X.dtype)

        return self

    def transform(self, X: torch.Tensor) -> torch.Tensor:
        if self.mean_ is None or self.std_ is None:
            raise RuntimeError("Scaler is not fitted. Call fit(X_train) first.")
        return (X - self.mean_) / self.std_

    def fit_transform(self, X: torch.Tensor) -> torch.Tensor:
        return self.fit(X).transform(X)

    def inverse_transform(self, X: torch.Tensor) -> torch.Tensor:
        if self.mean_ is None or self.std_ is None:
            raise RuntimeError("Scaler is not fitted. Call fit(X_train) first.")
        return X * self.std_ + self.mean_
