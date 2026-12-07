import pandas as pd
import matplotlib.pyplot as plt
from matplotlib.widgets import Slider
import subprocess
from io import StringIO
import sys

print("C++ kodu derleniyor...")
compile_cmd = ["g++", "-std=c++17", "interactive_demo.cpp", "-o", "demo_exec"]
if subprocess.run(compile_cmd).returncode != 0:
    print("Derleme hatası! Lütfen terminal loglarını kontrol edin.")
    sys.exit(1)

exe_name = "./demo_exec" if sys.platform != "win32" else "demo_exec.exe"

def get_data(cp, ci, cd, sp, si, sd, hp, hi, hd, freq):
    cmd = [
        exe_name, 
        str(cp), str(ci), str(cd), 
        str(sp), str(si), str(sd), 
        str(hp), str(hi), str(hd),
        str(freq)
    ]
    res = subprocess.run(cmd, capture_output=True, text=True)
    return pd.read_csv(StringIO(res.stdout))

fig, axs = plt.subplots(3, 1, figsize=(12, 9))
plt.subplots_adjust(bottom=0.40, hspace=0.4)
fig.suptitle("SHERIFF MOD-CTRL: Gerçek Kapalı-Çevrim PID Simülasyonu", fontsize=15, fontweight='bold')

init_vals = {
    'cp': 0.5, 'ci': 0.2, 'cd': 0.05,
    'sp': 0.25, 'si': 0.0, 'sd': 0.0,
    'hp': 2.0, 'hi': 0.0, 'hd': 0.1,
    'freq': 1.5
}

df = get_data(*init_vals.values())

# 1. Grafik: Sadece cx (Piksel Hatası)
line_cx, = axs[0].plot(df['time'], df['cx'], 'r-', label='Kamera Sensöründeki Yeri (cx)', linewidth=2)
axs[0].axhline(320, color='k', linestyle='--', label='Kamera Merkezi (320px)')
axs[0].set_title("Kameranın Gördüğü Piksel (Kapalı Çevrim)")
axs[0].legend(loc='upper right')

# 2. Grafik: Gerçek Hedef vs Pan Açısı (PID'nin başarısı burada görülür)
line_theta, = axs[1].plot(df['time'], df['theta_target'], color='gray', linestyle='--', label='Hedefin Gerçek Açısı (Manevra)', linewidth=2)
line_pan, = axs[1].plot(df['time'], df['pan_deg'], 'b-', label='Kameranın Baktığı Açı (PID)', linewidth=2)
axs[1].set_title("Kamera Takip Başarısı (Pan PID)")
axs[1].legend(loc='upper right')

# 3. Grafik: Tekerlek Hızları
line_wl, = axs[2].plot(df['time'], df['wheel_l'], 'g-', label='Sol Tekerlek', linewidth=2)
line_wr, = axs[2].plot(df['time'], df['wheel_r'], color='purple', linestyle='--', label='Sağ Tekerlek', linewidth=2)
axs[2].axhline(0, color='k', linewidth=1)
axs[2].set_title("Motor Gücü (%)")
axs[2].legend(loc='upper right')
axs[2].set_xlabel("Zaman (saniye)")

# 4. Slider Arayüzü Ekleme
w, h = 0.18, 0.02 
color_cam, color_spd, color_hdg = 'lightgoldenrodyellow', 'lightcyan', 'mistyrose'

ax_cp = plt.axes([0.12, 0.25, w, h], facecolor=color_cam)
ax_ci = plt.axes([0.12, 0.20, w, h], facecolor=color_cam)
ax_cd = plt.axes([0.12, 0.15, w, h], facecolor=color_cam)

ax_sp = plt.axes([0.45, 0.25, w, h], facecolor=color_spd)
ax_si = plt.axes([0.45, 0.20, w, h], facecolor=color_spd)
ax_sd = plt.axes([0.45, 0.15, w, h], facecolor=color_spd)

ax_hp = plt.axes([0.78, 0.25, w, h], facecolor=color_hdg)
ax_hi = plt.axes([0.78, 0.20, w, h], facecolor=color_hdg)
ax_hd = plt.axes([0.78, 0.15, w, h], facecolor=color_hdg)

ax_freq = plt.axes([0.12, 0.05, 0.84, 0.02], facecolor='lightgray')

sl_cp = Slider(ax_cp, 'Cam Kp', 0.0, 3.0, valinit=init_vals['cp'])
sl_ci = Slider(ax_ci, 'Cam Ki', 0.0, 1.0, valinit=init_vals['ci'])
sl_cd = Slider(ax_cd, 'Cam Kd', 0.0, 0.5, valinit=init_vals['cd'])

sl_sp = Slider(ax_sp, 'Spd Kp', 0.0, 1.0, valinit=init_vals['sp'])
sl_si = Slider(ax_si, 'Spd Ki', 0.0, 0.5, valinit=init_vals['si'])
sl_sd = Slider(ax_sd, 'Spd Kd', 0.0, 0.5, valinit=init_vals['sd'])

sl_hp = Slider(ax_hp, 'Head Kp', 0.0, 5.0, valinit=init_vals['hp'])
sl_hi = Slider(ax_hi, 'Head Ki', 0.0, 1.0, valinit=init_vals['hi'])
sl_hd = Slider(ax_hd, 'Head Kd', 0.0, 1.0, valinit=init_vals['hd'])

sl_freq = Slider(ax_freq, 'Manevra Hızı', 0.1, 5.0, valinit=init_vals['freq'])

def update(val):
    new_df = get_data(
        sl_cp.val, sl_ci.val, sl_cd.val,
        sl_sp.val, sl_si.val, sl_sd.val,
        sl_hp.val, sl_hi.val, sl_hd.val,
        sl_freq.val
    )
    
    # Tüm çizgileri yeni fizik kurallarıyla güncelle
    line_cx.set_ydata(new_df['cx'])
    line_theta.set_ydata(new_df['theta_target'])
    line_pan.set_ydata(new_df['pan_deg'])
    line_wl.set_ydata(new_df['wheel_l'])
    line_wr.set_ydata(new_df['wheel_r'])
    
    # 10 saniyelik yeni X eksenine göre grafiği ölçekle
    for ax in axs:
        ax.set_xlim(new_df['time'].min(), new_df['time'].max())
        ax.relim()
        ax.autoscale_view()
    
    fig.canvas.draw_idle()

sliders = [sl_cp, sl_ci, sl_cd, sl_sp, sl_si, sl_sd, sl_hp, sl_hi, sl_hd, sl_freq]
for sl in sliders:
    sl.on_changed(update)

plt.show()
