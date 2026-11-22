# CAD sources for the 2P box light

Written by `build_assembly.py`. The files live in `cad/`, which is not tracked:
McMaster-Carr's CAD is fetched from the product page (the CAD drop-down, 3-D STEP),
Adafruit's from its `Adafruit_CAD_Parts` repository (MIT), and `cad/derived/` is
written by `freecadcmd derive_upright.py`. The assembly records the same hashes and
refuses a file that differs.

| From | Part | File | SHA-256 | Source |
|---|---|---|---|---|
| Adafruit (Adafruit_CAD_Parts, MIT) | 1439 | `cad/adafruit/1445 16mm button.step` | `19c43f59774e5e0b23bb25ec89e4b1b4b530b99317e12e72449a4ffab1c6bdb7` | <https://raw.githubusercontent.com/adafruit/Adafruit_CAD_Parts/main/1145%2016mm%20button/1445%2016mm%20button.step> |
| Adafruit (Adafruit_CAD_Parts, MIT) | 2278 | `cad/adafruit/2278 RGB Matrix 4mm.step` | `09155e3e5ac5d33d44699c95e9a5b855ad73b58ee135d84cddffe2b4d8692c2b` | <https://raw.githubusercontent.com/adafruit/Adafruit_CAD_Parts/main/2278%20RGB%20Matrix%204mm/2278%20RGB%20Matrix%204mm.step> |
| Adafruit (Adafruit_CAD_Parts, MIT) | 5778 | `cad/adafruit/5778 Matrix Portal S3.step` | `88999437f688b44ea3e4bde69e9ca13b427239e6ceaa7670e346cd56e25ea63c` | <https://raw.githubusercontent.com/adafruit/Adafruit_CAD_Parts/main/5778%20Matrix%20Portal%20S3/5778%20Matrix%20Portal%20S3.step> |
| McMaster-Carr | 5969N14 | `cad/mcmaster/5969N14_Miniature T-Slotted Framing.STEP` | `015a4f1f54560ee036f7a381ff65c96737f1679174df14aa4062244d8ef0b919` | <https://www.mcmaster.com/mvD/Library/CAD2/20261103/D804C658/5969N14_Miniature%20T-Slotted%20Framing.STEP> |
| McMaster-Carr | 5969N21 | `cad/mcmaster/5969N21_M3 Self-Aligning Nut.STEP` | `a11b54a9d30b78ba3ea157c360adbe985dc38dfdc9e8bca0e89b213c93df7c05` | <https://www.mcmaster.com/mvD/Library/CAD2/20261103/23AFD860/5969N21_M3%20Self-Aligning%20Nut.STEP> |
| McMaster-Carr | 5969N25 | `cad/mcmaster/5969N25_5mm Long.STEP` | `0a4a9d37896604c60839e00213aa252c7bb724bdac0f5ead006fdd0178ce7b01` | <https://www.mcmaster.com/mvD/Library/CAD2/20261103/9DBAD41B/5969N25_5mm%20Long.STEP> |
| McMaster-Carr | 5969N36 | `cad/mcmaster/5969N36_Extended Surface Bracket for 10mm High Rail Miniature T-Slotted Framing.STEP` | `25a0044d97db9f259d9f44245a7a646624c86fe5af1fa6de44ba501f528effdd` | <https://www.mcmaster.com/mvD/Library/CAD2/20261103/C04E7B5B/5969N36_Extended%20Surface%20Bracket%20for%2010mm%20High%20Rail%20Miniature%20T-Slotted%20Framing.STEP> |
| McMaster-Carr | 5969N42 | `cad/mcmaster/5969N42_Corner Bracket for Single Rail Miniature T-Slotted Framing.STEP` | `893ae50514856db88ac3c0971973ea8cb48b5587208704387fb7e4e649bdaf79` | <https://www.mcmaster.com/mvD/Library/CAD2/20261103/DCCE24D3/5969N42_Corner%20Bracket%20for%20Single%20Rail%20Miniature%20T-Slotted%20Framing.STEP> |
| McMaster-Carr | 91292A115 | `cad/mcmaster/91292A115_18-8 Stainless Steel Socket Head Screw.STEP` | `0c808c3a59d782cc71aa96f30b5a90e0b4521182d67378519a63ed1bb4ec135e` | <https://www.mcmaster.com/mvD/Library/CAD2/20261107/6B068902/91292A115_18-8%20Stainless%20Steel%20Socket%20Head%20Screw.STEP> |
| McMaster-Carr | 91585A214 | `cad/mcmaster/91585A214_18-8 Stainless Steel Dowel Pin.STEP` | `492f5e1e3cea3b1a226e718161cd7e50a24a93af617a0786d1c49bc524aa3369` | <https://www.mcmaster.com/mvD/Library/CAD2/20260107/8D60A3C8/91585A214_18-8%20Stainless%20Steel%20Dowel%20Pin.STEP> |
| McMaster-Carr | 92015A105 | `cad/mcmaster/92015A105_18-8 Stainless Steel Cup-Point Set Screw.STEP` | `51e6e460c8906f20388fd5d1e67810b229c3652b88f30b56dedbade6802b5c2f` | <https://www.mcmaster.com/mvD/Library/CAD2/20261107/EA560DF1/92015A105_18-8%20Stainless%20Steel%20Cup-Point%20Set%20Screw.STEP> |
| McMaster-Carr | 92855A309 | `cad/mcmaster/92855A309_18-8 Stainless Steel Low-Profile Socket Head Screws.STEP` | `bbb6d704020a806ac3bbb5b304a73d3a61860a3ddcc3881de742b9d4b572b1a7` | <https://www.mcmaster.com/mvD/Library/CAD2/20261106/93FF92DA/92855A309_18-8%20Stainless%20Steel%20Low-Profile%20Socket%20Head%20Screws.STEP> |
| McMaster-Carr | 93475A210 | `cad/mcmaster/93475A210_18-8 Stainless Steel General Purpose Washer.STEP` | `7df3e3bbcfbe15e309b5eecda54abd012888bd27e8474198f7d595d05ad5475f` | <https://www.mcmaster.com/mvD/Library/CAD2/20261107/FEED1AD7/93475A210_18-8%20Stainless%20Steel%20General%20Purpose%20Washer.STEP> |
| McMaster-Carr | 94180A331 | `cad/mcmaster/94180A331_Brass Tapered Heat-Set Inserts for Plastic.STEP` | `b9e78316adf5914d9d6a2e4f47a8f997823d9eaad62602a79ee0a01f1d73425f` | <https://www.mcmaster.com/mvD/Library/CAD2/20261107/CF55DBEE/94180A331_Brass%20Tapered%20Heat-Set%20Inserts%20for%20Plastic.STEP> |
| McMaster-Carr | 9540K702 | `cad/mcmaster/9540K702_SBR Rubber Unthreaded-Hole Bumper.STEP` | `0e62284dcdced5ac72951393c61116ab259d9710ae098599e8b388411ecddd50` | <https://www.mcmaster.com/mvD/Library/CAD2/20261106/8E662D25/9540K702_SBR%20Rubber%20Unthreaded-Hole%20Bumper.STEP> |
| McMaster-Carr | 95947A018 | `cad/mcmaster/95947A018_Lightweight Aluminum Female Threaded Hex Standoff.STEP` | `620b9eda2adfe70601c49c786aeaf45f425d26fa16cec9f7084edfeaab807d28` | <https://www.mcmaster.com/mvD/Library/CAD2/20261106/7485DD7E/95947A018_Lightweight%20Aluminum%20Female%20Threaded%20Hex%20Standoff.STEP> |
| derived | 5969N14 (cut) | `cad/derived/5969N14-upright-291.7.step` | `73f44befda37dea889291661d98dbd87c700825ae1bd8578095392f68c9dafcd` | derive_upright.py from the 5969N14 vendor STEP |
