"""Synthetic e2e: tilted receipt (mode 0) and duplex (mode 1) raw bins -> PDF in consume."""
from __future__ import annotations
import os, re, sys, time
from pathlib import Path
import cv2, numpy as np
from fastapi.testclient import TestClient
REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
if REPO_ROOT not in sys.path: sys.path.insert(0, REPO_ROOT)
from sidecar.server import SidecarConfig, create_app  # noqa: E402

def _receipt(w=1240, h=1600, angle=3.0):
    img = np.zeros((h, w, 3), np.uint8)
    cv2.rectangle(img, (340, 150), (900, 1450), (235, 235, 235), -1)
    for y in range(300, 1300, 90):
        cv2.rectangle(img, (400, y), (840, y + 22), (30, 30, 30), -1)
    m = cv2.getRotationMatrix2D((w/2, h/2), angle, 1.0)
    return cv2.warpAffine(img, m, (w, h), borderValue=(0,0,0))

def _simplex_raw(img_bgr):
    rgb = img_bgr[:, :, ::-1]
    h = (rgb.shape[0] // 8) * 8
    return rgb[:h].tobytes()  # blocks of [pix][tail] read back continuously, as firmware/browser do

def _duplex_raw(front_bgr, rear_bgr):
    # Inverse of decoder: front=[h0.R,h1.G,h0.B], rear=[h1.R,h0.G,h1.B], front mirrored on decode
    f = cv2.flip(front_bgr[:, :, ::-1], 1).astype(np.uint8)  # RGB, pre-mirror
    r = rear_bgr[:, :, ::-1].astype(np.uint8)
    h = (f.shape[0] // 8) * 8; f, r = f[:h], r[:h]
    w = f.shape[1]
    h0 = np.stack([f[:,:,0], r[:,:,1], f[:,:,2]], -1)
    h1 = np.stack([r[:,:,0], f[:,:,1], r[:,:,2]], -1)
    return np.concatenate([h0, h1], axis=1).tobytes()

def _pdf_pages(pdf: bytes):
    boxes = re.findall(rb"/MediaBox\s*\[([\d. ]+)\]", pdf)
    return [tuple(float(x) for x in b.split()) for b in boxes]

def _run(tmp_path, raw, mode_id, side):
    cfg = SidecarConfig(consume_dir=tmp_path/"consume", data_dir=tmp_path/"data",
                        auth_header="Authorization", auth_token="Bearer t",
                        default_profile="auto", debug=False, raw_ttl_days=14)
    with TestClient(create_app(cfg)) as c:
        assert c.get("/upload").status_code == 200  # firmware health probe
        r = c.post("/upload", content=raw, headers={
            "Authorization": "Bearer t", "X-D600-Mode-Id": str(mode_id),
            "X-D600-Side": side, "X-D600-Color": "color", "X-D600-DPI": "300"})
        assert r.status_code == 200, r.text
        pdf = cfg.consume_dir / f"{r.json()['job_id']}.pdf"
        for _ in range(200):
            if pdf.exists(): break
            time.sleep(0.05)
        assert pdf.exists()
        return pdf.read_bytes()

def test_mode0_tilted_receipt_cropped_pdf(tmp_path):
    pdf = _run(tmp_path, _simplex_raw(_receipt()), 0, "front")
    pages = _pdf_pages(pdf)
    assert len(pages) == 1
    w_pt = pages[0][2] - pages[0][0]
    # Full frame would be 1240px@300dpi = 297.6pt; cropped receipt ~560px = 134pt
    assert 100 < w_pt < 200, w_pt

def test_mode1_duplex_two_pages(tmp_path):
    pdf = _run(tmp_path, _duplex_raw(_receipt(angle=2.0), _receipt(angle=-2.0)), 1, "duplex")
    assert len(_pdf_pages(pdf)) == 2

def test_restart_recovers_unfinished_job(tmp_path):
    cfg = SidecarConfig(consume_dir=tmp_path/"consume", data_dir=tmp_path/"data",
                        auth_header="Authorization", auth_token="",
                        default_profile="auto", debug=False, raw_ttl_days=14)
    cfg.raw_dir.mkdir(parents=True)
    (cfg.raw_dir/"d600_old_m0_abc123.bin").write_bytes(_simplex_raw(_receipt()))
    (cfg.raw_dir/"d600_old_m0_abc123.meta.json").write_text(
        '{"mode_id":0,"side":"front","color":"color","dpi":300,"profile":"auto"}')
    with TestClient(create_app(cfg)):
        pdf = cfg.consume_dir/"d600_old_m0_abc123.pdf"
        for _ in range(200):
            if pdf.exists(): break
            time.sleep(0.05)
        assert pdf.exists()

def test_duplex_card_colors_preserved(tmp_path):
    # Colored card (known BGR) tilted on black transport, both sides.
    from sidecar.bin2pdf import convert_bin_to_pdf
    from sidecar.decoder import ScanMeta
    from sidecar.pipeline import ProcessOptions
    card_bgr = (180, 110, 40)
    def card(angle):
        img = np.zeros((900, 1240, 3), np.uint8)
        cv2.rectangle(img, (300, 250), (940, 650), card_bgr, -1)
        cv2.rectangle(img, (360, 320), (700, 380), (240, 240, 240), -1)
        m = cv2.getRotationMatrix2D((620, 450), angle, 1.0)
        return cv2.warpAffine(img, m, (1240, 900), borderValue=(0,0,0))
    raw = _duplex_raw(card(3.0), card(-3.0))
    dbg = tmp_path / "dbg"
    pdf, profs = convert_bin_to_pdf(raw, ScanMeta(mode_id=1, side="duplex", color="color", dpi=300, profile="photo"),
                                    ProcessOptions(profile="photo"), debug_dir=dbg)
    assert len(_pdf_pages(pdf)) == 2
    for side in ("front", "rear"):
        final = cv2.imread(str(dbg / f"{side}_04_enhanced.png"))
        h, w = final.shape[:2]
        assert 380 < h < 470 and 600 < w < 700, (side, final.shape)  # cropped to card, not full frame
        center = final[h//2 + 80, w//2].astype(int)  # solid card area below white stripe
        assert np.all(np.abs(center - np.array(card_bgr)) <= 6), (side, center)
