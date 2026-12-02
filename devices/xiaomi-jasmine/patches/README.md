# Kernel patches

`build.sh` applies `*.patch` here in name order, with `git apply`, to a clean checkout of
`KERNEL_TAG` (see `device.conf`). A patch that does not apply fails the build.

## 0001-ipa-v2.6l-sdm660-mainline-pr250.patch

- **Source:** https://github.com/sdm660-mainline/linux/pull/250, "IPA2 support (New iteration)".
  Head commit `77e3fe8f83d0a6dae0e9e1f833baa7995a1d3d85`, base `4f433ddb904f09ee010592d449abf191d3badaad`.
  The file is a `git diff` of that range and applies cleanly to `v7.2.15-sdm660`.
- **Status:** the PR is open, so this is experimental. Its `sdm630.dtsi` IPA node says the
  register split is illustrative.
- **Enables:** the IPA v2.6L driver. IPA probes ("IPA driver setup completed successfully"),
  `rmnet_ipa0` appears, and ModemManager lists the modem. That is the path for calls and SMS.
  Without the patch ModemManager refuses the modem ("Failed to find a net port in the QMI modem").
  Mobile data is not verified.
- **Depends on diag-router:** it must run from boot (`diag-router.service`, `DIAG_ROUTER_REF` in
  `device.conf`). Without it the modem crashes before ModemManager can talk to it.
- **Measured** on the Mi A2 on 2026-11-28: no modem crashes, firmware MPSS.AT.3.1, ModemManager
  state `failed: sim-missing` because no SIM was inserted.

## 0002-ipa-v2-skip-modem-exception-reset.patch

- **Source:** ours, on top of 0001.
- **Fixes:** every modem stop hung forever, so `systemctl reboot` never finished (sshd gone,
  screen black, kernel still answering ping). On a modem stop the IPA driver resets the modem
  endpoints through the command channel. On v2.6L that channel faults in the SMMU and the
  pipeline-clear tag never arrives. `ipa_cmd_pipeline_clear_wait()` waits without a timeout,
  and rmtfs (which stops the modem on SIGTERM) sat in D state with it.
- **Change:** skip that reset on IPA v2.x, like 0001 already skips `modem_pause_all`.
- **Measured** on the Mi A2 on 2026-11-28: `systemctl stop rmtfs` stops the modem in 1 s
  (was: never), the modem and Wi-Fi come back on `systemctl start rmtfs`, and
  `systemctl reboot --reboot-argument=bootloader` lands in fastboot (systemd shutdown 2.6 s).

## 0004-tas2557-program-and-asi16-parameters.patch

- **Source:** ours. Bring-up knobs for the TAS2557 speaker amp: `program` (firmware program at the
  next power-up) and `asi16` (16-bit ASI word), both module parameters writable at runtime.
- **Result:** neither changed the sound. The speaker problems were 0007 and the 16-bit PCM rule
  (`rootfs/usr/share/wireplumber/wireplumber.conf.d/51-jasmine-speaker-s16.conf`).

## 0007-tas2557-asi-offset-0-in-i2s.patch

- **Source:** ours.
- **Fixes:** music crackled on the speaker at every volume, while quiet test tones sounded clean.
  The driver set an ASI data offset of 1 BCLK on top of I2S, which already delays the data by one,
  so the amp read every sample a bit late: `x<<1` with the sign bit lost, and everything above
  half scale wrapped around.
- **Change:** offset 0 for channel 0 (and one less for channel 1).
- **Measured** on the Mi A2 on 2026-11-30 with the phone's own mic (S16 capture, 8192-point FFT,
  share of the tone in the recording) for a 440 Hz tone through the speaker:

  | ASI offset | 0.4 of full scale | 0.9 of full scale |
  |---|---|---|
  | 1 (before) | 8% (spurs around 6.4 kHz) | 0% |
  | 0 (after) | 89% | 100% |

  The ASI word length (32/16 bit) and the WCLK divider (64/32) made no difference. As a reference,
  the earpiece (PM660L codec) played the same tone cleanly into the same mic. The owner confirmed
  by ear that music and YouTube now sound right.

## 0005-asoc-qdsp6-q6voice-call-audio.patch

- **Source:** Stephan Gerhold's q6voice series from
  [msm8916-mainline/linux](https://github.com/msm8916-mainline/linux) (wip/msm8916/7.3), plus SDM660
  routes: microphones on LPI_MI2S_TX_3, earpiece on LPI_MI2S_RX_0, the MVM/CVS/CVP APR services in
  sdm630.dtsi and a CS-Voice front end on the Mi A2 sound card.
- **Why:** call audio runs inside the ADSP; userspace (`q6voiced`, see `device.conf`) opens the
  CS-Voice PCM while ModemManager reports a call.
- **Measured** on the Mi A2 on 2026-12-02: the q6voice modules load, the sound card shows
  `00-02: CS-Voice`, `q6voiced.service` runs. Not yet tested in a real call (no SIM in the phone).

## 0006-media-jasmine-cameras-m0rf30-pr267.patch

- **Source:** Gianluca Boiano (@M0Rf30), [sdm660-mainline#267](https://github.com/sdm660-mainline/linux/pull/267):
  Sony IMX486 and IMX376 drivers, the DW9763/DW9768 focus actuator, SDM660 CAMSS fixes and the
  Mi A2 camera nodes.
- **Measured** on the Mi A2 on 2026-12-02: `imx486 3-0010`, `imx376 2-001a`, `imx376 3-001a` and
  both actuators bind (they read their chip IDs), `/dev/media0` and the CAMSS video nodes appear.
  No picture captured yet (needs a libcamera pipeline).
