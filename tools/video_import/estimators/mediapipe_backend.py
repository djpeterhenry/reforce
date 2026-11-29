"""MediaPipe Pose Landmarker backend (Apache-2.0 code and model). CPU, ~50-75 frames a second on an M4 Pro.

Model: pose_landmarker_heavy.task in the models folder, downloaded on first use from
https://storage.googleapis.com/mediapipe-models/pose_landmarker/pose_landmarker_heavy/float16/latest/pose_landmarker_heavy.task
"""
from pathlib import Path
import urllib.request
import numpy as np
import mediapipe as mp
from mediapipe.tasks.python import vision, BaseOptions
from estimators import Candidate

NAME = 'mediapipe'
URL = ('https://storage.googleapis.com/mediapipe-models/pose_landmarker/pose_landmarker_heavy/float16/latest/'
       'pose_landmarker_heavy.task')
# MediaPipe's 33 landmarks for landmarks.JOINTS (COCO-17, heels 29/30, foot index (toes) 31/32)
MP = [0, 2, 5, 7, 8, 11, 12, 13, 14, 15, 16, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32]


class Backend:
    def __init__(self, models_dir, max_people):
        model = Path(models_dir) / 'pose_landmarker_heavy.task'
        if not model.exists():
            model.parent.mkdir(parents=True, exist_ok=True)
            urllib.request.urlretrieve(URL, model)
        opts = vision.PoseLandmarkerOptions(
            base_options=BaseOptions(model_asset_path=str(model)), running_mode=vision.RunningMode.VIDEO,
            num_poses=max_people, min_pose_detection_confidence=0.5, min_pose_presence_confidence=0.5,
            min_tracking_confidence=0.5)
        self.lm = vision.PoseLandmarker.create_from_options(opts)
        self.last = -1

    def frame(self, rgb, t_ms):
        t_ms = max(t_ms, self.last + 1)  # strictly increasing
        self.last = t_ms
        r = self.lm.detect_for_video(mp.Image(image_format=mp.ImageFormat.SRGB, data=rgb), t_ms)
        out = []
        for wl, il in zip(r.pose_world_landmarks, r.pose_landmarks):
            w = np.array([(wl[i].x, -wl[i].y, -wl[i].z) for i in MP])       # y up, z towards the camera
            im = np.array([(il[i].x, il[i].y) for i in MP])
            vis = np.array([il[i].visibility for i in MP])
            pres = np.array([il[i].presence for i in MP])
            inside = ((im[:, 0] > -0.01) & (im[:, 0] < 1.01) & (im[:, 1] > -0.01) & (im[:, 1] < 1.01)).astype(float)
            out.append(Candidate(world=w, image=im, conf=np.clip(vis * np.maximum(pres, 0.5) * inside, 0, 1)))
        return out

    def close(self):
        self.lm.close()
