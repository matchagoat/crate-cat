# Erzeugt htdemucs.onnx: den Kern von HTDemucs v4 (Meta, MIT) OHNE STFT/iSTFT – die rechnet Crate Cat selbst (Core/StemSeparator).
# Eingänge: mix [1,2,343980] (normiert), mag [1,4,2048,336] (STFT als Re/Im-Kanäle)
# Ausgänge: spec_out [1,4,4,2048,336] (Re/Im je Stem), time_out [1,4,2,343980]
# Aufruf: TORCH_HOME=<cache> python export_htdemucs.py <ziel.onnx>   (lädt die offiziellen Gewichte von dl.fbaipublicfiles.com)
import sys, torch
from demucs.pretrained import get_model
from einops import rearrange
bag = get_model("htdemucs"); m = bag.models[0].eval()
L = int(m.segment * m.samplerate)   # 343980 Samples = 7,8 s

class Core(torch.nn.Module):
    def __init__(self, m): super().__init__(); self.m = m
    def forward(self, mix, mag):
        m = self.m
        x = mag
        B, C, Fq, T = x.shape
        mean = x.mean(dim=(1, 2, 3), keepdim=True); std = x.std(dim=(1, 2, 3), keepdim=True)
        x = (x - mean) / (1e-5 + std)
        xt = mix
        meant = xt.mean(dim=(1, 2), keepdim=True); stdt = xt.std(dim=(1, 2), keepdim=True)
        xt = (xt - meant) / (1e-5 + stdt)
        saved, saved_t, lengths, lengths_t = [], [], [], []
        for idx, encode in enumerate(m.encoder):
            lengths.append(x.shape[-1]); inject = None
            if idx < len(m.tencoder):
                lengths_t.append(xt.shape[-1]); tenc = m.tencoder[idx]; xt = tenc(xt)
                if not tenc.empty: saved_t.append(xt)
                else: inject = xt
            x = encode(x, inject)
            if idx == 0 and m.freq_emb is not None:
                frs = torch.arange(x.shape[-2], device=x.device)
                emb = m.freq_emb(frs).t()[None, :, :, None].expand_as(x)
                x = x + m.freq_emb_scale * emb
            saved.append(x)
        if m.crosstransformer:
            if m.bottom_channels:
                b, c, f, t = x.shape
                x = rearrange(x, "b c f t-> b c (f t)"); x = m.channel_upsampler(x)
                x = rearrange(x, "b c (f t)-> b c f t", f=f); xt = m.channel_upsampler_t(xt)
            x, xt = m.crosstransformer(x, xt)
            if m.bottom_channels:
                x = rearrange(x, "b c f t-> b c (f t)"); x = m.channel_downsampler(x)
                x = rearrange(x, "b c (f t)-> b c f t", f=f); xt = m.channel_downsampler_t(xt)
        for idx, decode in enumerate(m.decoder):
            skip = saved.pop(-1); x, pre = decode(x, skip, lengths.pop(-1))
            offset = m.depth - len(m.tdecoder)
            if idx >= offset:
                tdec = m.tdecoder[idx - offset]; length_t = lengths_t.pop(-1)
                if tdec.empty:
                    pre = pre[:, :, 0]; xt, _ = tdec(pre, None, length_t)
                else:
                    skip = saved_t.pop(-1); xt, _ = tdec(xt, skip, length_t)
        S = len(m.sources)
        x = x.view(B, S, -1, Fq, T) * std[:, None] + mean[:, None]
        xt = xt.view(B, S, -1, L) * stdt[:, None] + meant[:, None]
        return x, xt

torch.backends.mha.set_fastpath_enabled(False)   # sonst nicht exportierbar
core = Core(m).eval()
mix = torch.randn(1, 2, L) * 0.1
z = m._spec(mix); mag = m._magnitude(z)
with torch.no_grad():
    torch.onnx.export(core, (mix, mag), sys.argv[1], input_names=["mix", "mag"],
                      output_names=["spec_out", "time_out"], opset_version=17, dynamo=False)
    xs, xt = core(mix, mag)
    full = m._ispec(m._mask(z, xs), L) + xt
    err = float((full - m(mix)).abs().max())
    print("Gegenprobe Kern vs. Original: max. Abweichung", err)
    assert err < 1e-4
