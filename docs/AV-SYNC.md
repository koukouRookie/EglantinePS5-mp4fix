# PS5 adaptive A/V latency compensation (MP4 Build 13)

Vulkan guest composite requests are timestamped before the GPU queue and measured at
the successful present submission of the real guest frame. Generated frames and loading
frames do not independently contribute observations. The reported time is **not**
physical scanout or a guest audio/video PTS comparison. It is an estimate of renderer
latency, including queue and fence waits, that can cause audio to lead video.

The native AudioOut worker applies a bounded stereo PCM history after pulling a full
256-frame grain from the existing guest sink. The guest audio counters, sample rate,
hardware pacing, and GPU timing are not changed. The read tap moves gradually with
linear interpolation. No buffer growth or blocking is introduced. History is reset
on pause, resume, and new audio streams. Automatic estimates are initialized for each
game session; OpenGL is unaffected. Isolated observations longer than 500 ms are
ignored rather than converting a loading stall into a large audio delay.

Maximum compensation: 500 ms (roughly 96 KiB per stereo stream), automatic by
default. For developer calibration the environment variable EDEN_AV_SYNC_DELAY_MS
may be set to 0 (disable), 1-500 (fixed milliseconds), or left unset (automatic).
This is a developer override, not a launcher GUI setting.

Diagnostics:
- EDEN_AV_SYNC_V13 enabled/manual_ms/max_ms: session configuration.
- EDEN_AV_SYNC_V13 real_frames/present_us/target_us: measured Vulkan presentation
  latency and target audio compensation.
- EDEN_AV_SYNC_V13 audio/applied_us/target_us: actual audio-stream delay and target.

Console test: compare the same cutscene with frame generation off and then on, using
native resolution; send eden_log.txt, stderr.log, and heap.log. Observe timing after
the estimate settles, after pausing/resuming, and during gameplay. External TV/audio
equipment latency or guest clock drift cannot be determined from host present timing
alone; if the residual offset increases continuously, guest timestamp instrumentation
is needed before claiming full clock synchronization.

Build 12 memory safety and previous staging changes are preserved. The Scan Visor
fix is intentionally separate.
