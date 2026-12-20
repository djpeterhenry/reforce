# toon_cutouts

Cuts cartoon performers out of a video as clean, beat-timed loops for reforce's flat toon dancers (engine/ToonFlats,
docs/dancers-design.md "Flat toon dancers"). **Nothing it makes is ever committed**: the video, the frames, the masks,
the cutouts and the config (which names the performers and where they are in the shot) live in
`~/reforce/toon_ref/`, outside the repo. Only this generic code is in the repo.

```
~/reforce/toon_ref/
  dance_4k.mp4                 the source
  work/frames/NNNN.png         every frame (ffmpeg -i dance_4k.mp4 -vsync 0 -start_number 0 work/frames/%04d.png)
  work/sam/NAME/               SAM 2.1 logits per performer (segment.py), owners.npz (owners.py)
  work/bg.npz, bg.png          the background plate (owners.py)
  cutouts/config.json          the shot's frame range, per performer: crop, prompt box and points, overrides
  cutouts/NAME/NAME.json       what reforce reads (engine/ToonFlats.hpp documents the fields)
  cutouts/NAME/NAME_atlas.png  the loop's drawings, padded cells, straight alpha
  cutouts/NAME/frames/NNN.png  every loop frame (RGBA), to look at
  cutouts/NAME/NAME_sheet.png  contact sheet: every frame over a checkerboard, a dark and a green background; the red
                               line is the floor (the anchor's row), the blue cross the anchor
```

Steps (python3.11; `python3.11 -m pip install "git+https://github.com/facebookresearch/sam2.git" opencv-python-headless`):

1. `segment.py [NAME ...]`: SAM 2.1 (hiera-large, MPS) video propagation in each performer's crop, from a box and
   positive points on the reference frame, both ways (about 5 minutes a performer on an M-series Mac).
2. `owners.py`: every performer's logits into the full frame; a pixel two claim goes to the higher logit (a
   neighbor's arm never ends up in a cutout); the background plate is each pixel's median over the frames nobody
   covers it.
3. `matte.py [NAME ...]`: the loop period (the lag at which the masked drawings repeat: cel animation reuses drawings
   exactly), the cleanest window, occluded frames swapped for the same drawing from another cycle, the edge snapped
   to the ink line (ink just outside SAM's mask comes back, a floor-colored halo just inside goes, the plate's color
   taken out of partly covered pixels), small holes filled, specks dropped, extra layers (`"dust"`: what differs
   from the plate in a box), levels (`"gain"`, `"gamma"`: the upload is dim), the loop rotated so frame 0 is on a
   downbeat of the source's music, identical drawings shared in the atlas, one px-to-stage scale for all (a standing
   kid is 1 stage unit).

Config overrides per performer: `"period"` (frames), `"window"` ([first, last] start index), `"sam"` (another
performer's masks: a second loop of the same one), `"gang": false` (only out by name), `"kind"` (`kid` counts for
the scale; `prop`, `dog` don't), `"scene"` ([u, d] where it stood), `"dust"` ([x0, y0, x1, y1]), `"hole_area"`,
`"speck"`, `"rigid"` (a prop another performer crossed in the shot, a bite out of it in some frames:
`{"good": [loop frames where it is whole], "region": [[x0, y0, x1, y1], ...] the prop alone, "align": [x0, y0, x1,
y1] a part intact everywhere}`, full-frame pixels; each other frame gets the region from the good frame that lines up
best, shifted up to 8 px, feathered; pick the good frames from the contact sheet. With `"follow": true` one good
frame (`"ref"`, default the first) gives the region to every frame, moved and turned sub-pixel to follow the intact
part (`"smooth"`: frames of smoothing round the loop, 0 off): the repaired part moves with the prop instead of
jumping between donors). With `"twins": true` (the best: the bass) each bitten frame takes the region from a
twin instead, a frame anywhere in the shot showing the same drawing (cels come back out of order, not only a loop
later) with nobody over it (`"twin_diff"`, default 3.5; `"twin_cover"`, px of others allowed near it, default 40;
`TWIN_DEBUG=1` lists the candidates): the cartoon's own drawing in every frame, so it moves as the cartoon does),
`"speed"` (the loop that many times faster: the same frames over fewer beats).
