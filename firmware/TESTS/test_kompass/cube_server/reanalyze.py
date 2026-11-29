"""Eine gespeicherte Aufnahme von Schritt 3 neu auswerten (z. B. nach Änderungen an imu_tool.py oder assistant.py).
Aufruf:  python reanalyze.py reports/20261129-152953_rotate.csv      (die Datei *_rotate_ref.csv daneben wird mitgelesen)"""
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import assistant as A  # noqa: E402
T = A.T


class Fus:   # Attrappe der Fusion: nur die Referenz-Kalibrierung wird gebraucht
    cal = None
    bref = None

    def apply_cal(self, v):
        c = self.cal
        w = [(v[i] - c["off"][i]) * c["scale"][i] for i in range(3)]
        return [c["sign"][i] * w[c["perm"][i]] for i in range(3)]


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    f = Path(sys.argv[1])
    d = T.load_csv(str(f))
    ex = np.loadtxt(f.with_name(f.stem + "_ref.csv"), delimiter=",", skiprows=1)
    a = A.assistant
    a.fusion, a.save_settings, a.valid_cal = Fus(), (lambda: None), (lambda c: True)
    ex = np.column_stack([ex[:, 0:3], ex[:, 3], ex[:, 4], ex[:, 5], ex[:, 6]])
    verdict, metrics = a._eval_rotate(d, ex, print)
    print("\nErgebnis:", verdict)
