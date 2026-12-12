import argparse
import json
import queue
import time

import cv2
import paho.mqtt.client as mqtt
import requests

ALAMAT_API = "http://127.0.0.1:8000"
BROKER = "broker.hivemq.com"
PORT_BROKER = 1883
TOPIK_MINTA = "smartdoor-a7k2/wajah/minta"
TOPIK_HASIL = "smartdoor-a7k2/wajah/hasil"
TOPIK_STATUS = "smartdoor-a7k2/status"
INDEKS_KAMERA = 0
HITUNG_MUNDUR_DETIK = 3

def potret(judul: str = "Kamera Smart Door", kamera=None) -> bytes | None:
    pinjam = kamera is not None
    if not pinjam:
        kamera = cv2.VideoCapture(INDEKS_KAMERA)
    if not kamera.isOpened():
        print("[!] Webcam tidak bisa dibuka")
        return None

    batas = time.time() + HITUNG_MUNDUR_DETIK
    foto = None
    while True:
        ok, frame = kamera.read()
        if not ok:
            break
        sisa = batas - time.time()
        if sisa <= 0:
            foto = frame
            break
        layar = frame.copy()
        cv2.putText(layar, f"Foto dalam {int(sisa) + 1}", (20, 50),
                    cv2.FONT_HERSHEY_SIMPLEX, 1.2, (0, 255, 0), 3)
        cv2.imshow(judul, layar)
        cv2.waitKey(1)

    if not pinjam:
        kamera.release()
        cv2.destroyAllWindows()
    else:
        cv2.destroyWindow(judul)
    if foto is None:
        return None
    ok, berkas = cv2.imencode(".jpg", foto)
    return berkas.tobytes() if ok else None

def panggil_api(jalur: str, foto: bytes, data: dict | None = None) -> dict:
    try:
        jawaban = requests.post(f"{ALAMAT_API}{jalur}", data=data or {},
                                files={"foto": ("foto.jpg", foto, "image/jpeg")}, timeout=60)
    except requests.RequestException as e:
        return {"error": f"API tidak bisa dihubungi: {e}"}
    try:
        isi = jawaban.json()
    except ValueError:
        return {"error": f"Jawaban API tidak valid (HTTP {jawaban.status_code})"}
    if jawaban.status_code != 200:
        return {"error": isi.get("detail", str(isi))}
    return isi

def cek_wajah_sekali(kamera=None) -> dict:
    foto = potret(kamera=kamera)
    if foto is None:
        return {"cocok": False, "nama": "-", "skor": 0.0, "alasan": "foto gagal"}
    hasil = panggil_api("/cek-wajah", foto)
    if "error" in hasil:
        return {"cocok": False, "nama": "-", "skor": 0.0, "alasan": hasil["error"]}
    return hasil

def perintah_daftar(args):
    for i in range(1, args.sampel + 1):
        input(f"Sampel {i}/{args.sampel}: hadap ke kamera, lalu tekan Enter...")
        foto = potret(f"Daftar {args.nama} ({i}/{args.sampel})")
        if foto is None:
            print("[!] Foto gagal, ulangi")
            continue
        print("   ->", panggil_api("/penghuni", foto, {"nama": args.nama}))

def perintah_tes(_args):
    print(json.dumps(cek_wajah_sekali(), indent=2))

def perintah_jaga(_args):
    kejadian: queue.Queue = queue.Queue()

    def saat_tersambung(klien, _u, _f, kode, _p=None):
        print(f"[MQTT] tersambung ke {BROKER} (kode {kode}). Webcam mati, menunggu ESP32 bangun...")
        klien.subscribe([(TOPIK_STATUS, 1), (TOPIK_MINTA, 1)])

    def saat_pesan(_klien, _u, pesan):
        teks = pesan.payload.decode(errors="ignore").strip()
        if pesan.topic == TOPIK_STATUS:
            kejadian.put(("status", teks))
        else:
            kejadian.put(("minta", teks))

    klien = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
    klien.on_connect = saat_tersambung
    klien.on_message = saat_pesan
    klien.connect(BROKER, PORT_BROKER, keepalive=30)
    klien.loop_start()

    aktif = False
    try:
        while True:
            try:
                jenis, isi = kejadian.get(timeout=0.5)
            except queue.Empty:
                continue

            if jenis == "status":
                aktif = (isi == "aktif")
                print(f"[STATUS] ESP32 {isi} (kamera tetap mati, tunggu tombol B)")
            elif jenis == "minta":
                if not aktif:
                    print("[!] Ada permintaan, tapi ESP32 belum aktif. Diabaikan.")
                    hasil = {"cocok": False, "nama": "-", "skor": 0.0, "alasan": "sistem tidak aktif"}
                else:
                    print("[MQTT] tombol B ditekan -> kamera NYALA")
                    hasil = cek_wajah_sekali()
                    print("[KAMERA] MATI")
                kirim = {"cocok": bool(hasil.get("cocok")), "nama": hasil.get("nama", "-"),
                         "skor": hasil.get("skor", 0.0)}
                klien.publish(TOPIK_HASIL, json.dumps(kirim), qos=1)
                print(f"[HASIL] {kirim}" + (f"  ({hasil['alasan']})" if "alasan" in hasil else ""))
    except KeyboardInterrupt:
        print("\nBerhenti.")
    finally:
        cv2.destroyAllWindows()
        klien.loop_stop()
        klien.disconnect()

def main():
    parser = argparse.ArgumentParser(description="Client kamera laptop untuk Smart Door")
    sub = parser.add_subparsers(dest="perintah", required=True)
    p_daftar = sub.add_parser("daftar", help="daftarkan wajah penghuni dari webcam")
    p_daftar.add_argument("--nama", required=True)
    p_daftar.add_argument("--sampel", type=int, default=3)
    p_daftar.set_defaults(fungsi=perintah_daftar)
    sub.add_parser("tes", help="cek wajah sekali").set_defaults(fungsi=perintah_tes)
    sub.add_parser("jaga", help="tunggu permintaan dari ESP32").set_defaults(fungsi=perintah_jaga)
    args = parser.parse_args()
    args.fungsi(args)

if __name__ == "__main__":
    main()
