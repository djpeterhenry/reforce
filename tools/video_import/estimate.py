"""One video -> common landmarks (landmarks.py) with any backend (tools/video_import). viral.py does this per dance;
this is for trying a clip by hand.

    tools/video_import/run estimate.py VIDEO OUT.npz [--estimator mediapipe] [--start S --end E] [--person auto|single|K]
        [--models ~/reforce/viral/models]
"""
import argparse, sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import estimators            # noqa: E402
import landmarks             # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('video'); ap.add_argument('out')
    ap.add_argument('--estimator', default='mediapipe')
    ap.add_argument('--start', type=float, default=0.0); ap.add_argument('--end', type=float, default=None)
    ap.add_argument('--person', default='auto')
    ap.add_argument('--flip', action='store_true')
    ap.add_argument('--models', default=str(Path.home() / 'reforce' / 'viral' / 'models'))
    a = ap.parse_args()
    d = estimators.run(a.estimator, a.video, Path(a.models).expanduser(), a.start, a.end, a.person, a.flip)
    landmarks.save(a.out, **d)


if __name__ == '__main__':
    main()
