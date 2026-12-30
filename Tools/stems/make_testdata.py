# Referenzdaten für die C++-Tests der Stem-Trennung (Tests/StemTests.cpp), erzeugt mit dem Original-Demucs (PyTorch).
# Aufruf: TORCH_HOME=<cache> python make_testdata.py <zielordner>
# Alle Dateien: float32, roh (little endian). Abschnitt L = 343980, F = 2048 Bins, T = 336 Frames.
import sys, os, numpy as np, torch
from demucs.pretrained import get_model
out = sys.argv[1]; os.makedirs(out, exist_ok=True)
m = get_model("htdemucs").models[0].eval(); L = int(m.segment * m.samplerate)
torch.backends.mha.set_fastpath_enabled(False)
sr = 44100; n = 20 * sr
rng = np.random.default_rng(1234)
t = np.arange(n) / sr
# „Musik-artig“: Basston, Akkord, Klicks (Drums), Rauschen – deterministisch
sig = np.zeros((2, n), np.float32)
sig += 0.25 * np.sin(2 * np.pi * 55 * t)
for f in (220, 277.18, 329.63): sig += 0.08 * np.sin(2 * np.pi * f * t + f)
beat = (np.arange(n) % (sr // 2)) < 600
sig += (beat * rng.standard_normal(n) * 0.3).astype(np.float32)
sig[1] *= 0.8; sig += 0.01 * rng.standard_normal((2, n)).astype(np.float32)
sig = sig.astype(np.float32)
sig.tofile(f"{out}/signal_2x{n}.f32")

# 1) STFT eines Abschnitts (wie im Modell: CaC-Kanäle re0, im0, re1, im1)
seg = torch.from_numpy(sig[:, :L].copy())[None]
z = m._spec(seg); mag = m._magnitude(z)
mag[0].numpy().astype(np.float32).tofile(f"{out}/spec_4x2048x336.f32")
# 2) iSTFT eines zufälligen Spektrums (2 Kanäle)
zr = torch.complex(torch.randn(1, 2, 2048, 336), torch.randn(1, 2, 2048, 336))
torch.view_as_real(zr)[0].numpy().astype(np.float32).tofile(f"{out}/ispec_in_2x2048x336x2.f32")
m._ispec(zr, L)[0].numpy().astype(np.float32).tofile(f"{out}/ispec_out_2x{L}.f32")
# 3) ganzes Modell auf einem Abschnitt
with torch.no_grad():
    m(seg)[0].numpy().astype(np.float32).tofile(f"{out}/segment_out_4x2x{L}.f32")
# 4) ganzes Signal, Abschnitte wie Crate Cat: Normierung mit Mittel/Streuung des Mono-Mixes, 25 % Überlappung, Dreiecks-Gewichte
ref = sig.mean(0); mean, std = ref.mean(), ref.std(); x = (sig - mean) / std
stride = int(0.75 * L)
w = np.concatenate([np.arange(1, L // 2 + 1), np.arange(L - L // 2, 0, -1)]).astype(np.float32); w /= w.max()
acc = np.zeros((4, 2, n), np.float64); wsum = np.zeros(n, np.float64)
with torch.no_grad():
    for start in range(0, n, stride):
        part = x[:, start:start + L]; valid = part.shape[1]
        if valid < L: part = np.pad(part, ((0, 0), (0, L - valid)))
        y = m(torch.from_numpy(part.copy())[None])[0].numpy()
        acc[:, :, start:start + valid] += y[:, :, :valid] * w[:valid]; wsum[start:start + valid] += w[:valid]
        if start + L >= n: break
stems = (acc / wsum * std + mean).astype(np.float32)
stems.tofile(f"{out}/stems_4x2x{n}.f32")
print("Referenzdaten geschrieben:", out)
