# SagaAudioPlay

Build the optional CMake target `SagaAudioPlay` to audition an audio bank with the same native playback code used by `AudioEngine`.

```cmd
SagaAudioPlay.exe showcase.json Music Beacon --seconds 6
SagaAudioPlay.exe showcase.json Music Beacon --seconds 6 --render mix.wav
```

The first command opens the default stereo playback device and prints its driver and name. The second writes a 48 kHz, stereo, 16-bit PCM WAV. Give the render a fresh output path. Both commands start all named events together. Device playback exits when all sounds finish or the duration expires. Offline export writes the specified duration.

## Bank format

```json
{
  "version": 1,
  "events": {
    "Beacon": {"clips": ["signal.wav"], "gain": 0.8},
    "Music": {"clips": ["score.wav"], "bus": "music", "stream": true, "loop": true},
    "Step": {
      "clips": ["stone.wav", "wood.wav"],
      "spatial": true, "priority": 2,
      "selector": "SurfaceType", "choices": {"Stone": 0, "Wood": 1}
    }
  }
}
```

Clip paths are relative to the bank directory. Event names must be unique across loaded banks. Resident clips decode at load time and simultaneous instances have independent playheads. Streaming opens a decoder per playing instance and reads incrementally. A bank reload atomically replaces its definitions after validation; playing instances continue. Unloading a bank stops its voices. The optional selector reads an object switch first, then a global state. Without a matching choice the event cycles through its clips. Priorities range from 0 to 3. At the 64-voice limit a higher priority can replace the oldest voice at the lowest priority.

## Runtime calls

```cpp
AudioEngine audio;
if (!audio.Initialize() || !audio.LoadBank("sounds/showcase.json"))
    throw std::runtime_error(audio.LastPlaybackError());

const auto music = audio.Play("Music");
audio.SetGlobalRTPC("MusicVolume", 0.5f);
const auto signal = audio.Play("Beacon");
audio.Stop(signal);
audio.FadeOut(music, 300);
```

The music, voice and effects buses accept `MusicVolume`, `VoiceVolume`, and `EffectsVolume` respectively. `MasterVolume` affects all buses. Levels use linear gain. The existing intent mapper and dispatcher can play the same bank by event name. Use `offlineOutput` and `RenderOffline` to pull interleaved float samples without a device, or `useNullBackend` when no audio processing is wanted. Keep lifecycle and control calls on a consistent owner thread; the device consumes audio independently.
