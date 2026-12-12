import json
import threading
from pathlib import Path

import cv2
import numpy as np
from deepface import DeepFace
from fastapi import FastAPI, File, Form, HTTPException, UploadFile

NAMA_MODEL = "SFace"
DETEKTOR = "yunet"
BATAS_JARAK = 0.65
FILE_DATA = Path(__file__).parent / "data" / "penghuni.json"

_kunci_file = threading.Lock()
app = FastAPI(title="API Verifikasi Wajah Smart Door", version="1.0")

def muat_data() -> dict:
    if not FILE_DATA.exists():
        return {}
    return json.loads(FILE_DATA.read_text(encoding="utf-8"))

def tulis_data(data: dict) -> None:
    FILE_DATA.parent.mkdir(parents=True, exist_ok=True)
    FILE_DATA.write_text(json.dumps(data), encoding="utf-8")

async def baca_gambar(foto: UploadFile) -> np.ndarray:
    isi = await foto.read()
    gambar = cv2.imdecode(np.frombuffer(isi, np.uint8), cv2.IMREAD_COLOR)
    if gambar is None:
        raise HTTPException(400, "File bukan gambar yang valid")
    return gambar

def sidik_wajah(gambar: np.ndarray) -> np.ndarray:
    try:
        hasil = DeepFace.represent(gambar, model_name=NAMA_MODEL,
                                   detector_backend=DETEKTOR, enforce_detection=True)
    except ValueError:
        raise HTTPException(422, "Wajah tidak terdeteksi, coba lebih dekat dan terang")
    if len(hasil) > 1:
        raise HTTPException(422, "Terdeteksi lebih dari satu wajah")
    vektor = np.array(hasil[0]["embedding"], dtype=np.float32)
    return vektor / np.linalg.norm(vektor)

def jarak_kosinus(a: np.ndarray, b: np.ndarray) -> float:
    return float(1.0 - np.dot(a, b))

@app.get("/")
def status():
    data = muat_data()
    return {"layanan": "verifikasi wajah smart door", "model": NAMA_MODEL,
            "jumlah_penghuni": len(data), "batas_jarak": BATAS_JARAK}

@app.get("/penghuni")
def daftar_penghuni():
    return {nama: len(sampel) for nama, sampel in muat_data().items()}

@app.post("/penghuni")
async def tambah_penghuni(nama: str = Form(...), foto: UploadFile = File(...)):
    nama = nama.strip()
    if not nama:
        raise HTTPException(400, "Nama tidak boleh kosong")
    vektor = sidik_wajah(await baca_gambar(foto))
    with _kunci_file:
        data = muat_data()
        data.setdefault(nama, []).append(vektor.round(6).tolist())
        tulis_data(data)
        jumlah = len(data[nama])
    return {"status": "tersimpan", "nama": nama, "jumlah_sampel": jumlah}

@app.delete("/penghuni/{nama}")
def hapus_penghuni(nama: str):
    with _kunci_file:
        data = muat_data()
        if nama not in data:
            raise HTTPException(404, "Nama tidak ditemukan")
        del data[nama]
        tulis_data(data)
    return {"status": "dihapus", "nama": nama}

@app.post("/cek-wajah")
async def cek_wajah(foto: UploadFile = File(...)):
    data = muat_data()
    if not data:
        return {"cocok": False, "nama": "-", "skor": 0.0, "alasan": "belum ada penghuni terdaftar"}

    vektor = sidik_wajah(await baca_gambar(foto))
    nama_terbaik, jarak_terbaik = "-", 2.0
    for nama, kumpulan in data.items():
        jarak = min(jarak_kosinus(vektor, np.array(s, dtype=np.float32)) for s in kumpulan)
        if jarak < jarak_terbaik:
            nama_terbaik, jarak_terbaik = nama, jarak

    cocok = jarak_terbaik <= BATAS_JARAK
    return {"cocok": cocok,
            "nama": nama_terbaik if cocok else "-",
            "skor": round(1.0 - jarak_terbaik, 3),
            "jarak": round(jarak_terbaik, 3)}

if __name__ == "__main__":
    import uvicorn
    uvicorn.run(app, host="0.0.0.0", port=8000)
