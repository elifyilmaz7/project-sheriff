# OUTLAW uzaktan kumanda: W A S D ile surus, 1 2 3 hiz, SPACE acil durdurma (UDP, 20 Hz)
# Calistirma: python outlaw_remote.py 10.235.155.151   (IP, OUTLAW'in seri monitorde yazdigi adres)

import json
import socket
import sys
import tkinter as tk

OUTLAW_IP = sys.argv[1] if len(sys.argv) > 1 else "10.235.155.151"  # OUTLAW ESP32 IP adresi
UDP_PORT = 8888

sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
pressed_keys = set()
speed_pwm = 180  # 1: 130 (Yavas), 2: 180 (Orta), 3: 240 (Hizli)
was_moving = False


def send_pkt(throttle: int, steer: int, estop: int = 0) -> None:
    payload = json.dumps(
        {"throttle": throttle, "steer": steer, "estop": estop}
    ).encode()
    sock.sendto(payload, (OUTLAW_IP, UDP_PORT))


def on_key_press(event) -> None:
    global speed_pwm
    k = event.keysym.lower()
    if k == "space":
        pressed_keys.clear()
        send_pkt(0, 0, estop=1)
        status_var.set("E-STOP GONDERILDI (0V)")
        return
    if k == "1":
        speed_pwm = 130
    elif k == "2":
        speed_pwm = 180
    elif k == "3":
        speed_pwm = 240
    elif k in ("w", "a", "s", "d"):
        pressed_keys.add(k)


def on_key_release(event) -> None:
    k = event.keysym.lower()
    pressed_keys.discard(k)


def on_focus_out(_event) -> None:
    pressed_keys.clear()
    send_pkt(0, 0, estop=0)


def tick() -> None:
    global was_moving
    throttle = 0
    steer = 0

    if "w" in pressed_keys:
        throttle += speed_pwm
    if "s" in pressed_keys:
        throttle -= speed_pwm
    if "d" in pressed_keys:
        steer -= int(speed_pwm * 0.8) if throttle != 0 else speed_pwm
    if "a" in pressed_keys:
        steer += int(speed_pwm * 0.8) if throttle != 0 else speed_pwm

    if throttle != 0 or steer != 0:
        send_pkt(throttle, steer, estop=0)
        was_moving = True
        status_var.set(f"AKTIF | Hiz:{speed_pwm} | Gaz:{throttle} | Yon:{steer}")
    elif was_moving:
        send_pkt(0, 0, estop=0)
        was_moving = False
        status_var.set(f"DURDU | Hiz:{speed_pwm} (W/A/S/D basili tut)")

    root.after(50, tick)  # 20 Hz paket akisi


root = tk.Tk()
root.title("OUTLAW Canli Kontrol")
root.geometry("360x160")

tk.Label(root, text="W / A / S / D : Surus (Basili Tut)", font=("Arial", 11, "bold")).pack(pady=(14, 4))
tk.Label(root, text="1: Yavas (130)   2: Orta (180)   3: Hizli (240)", font=("Arial", 9)).pack()
tk.Label(root, text="SPACE : Acil Durdurma (E-STOP)", fg="red", font=("Arial", 9, "bold")).pack(pady=4)

status_var = tk.StringVar(value=f"HAZIR | Hiz:{speed_pwm} (Pencereye tikla ve W/A/S/D kullan)")
tk.Label(root, textvariable=status_var, font=("Consolas", 10)).pack(pady=10)

root.bind("<KeyPress>", on_key_press)
root.bind("<KeyRelease>", on_key_release)
root.bind("<FocusOut>", on_focus_out)

tick()
root.mainloop()