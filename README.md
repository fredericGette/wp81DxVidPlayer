# wp81DxVidPlayer

Windows Phone 8.1 DirectX application playing, with the lowest latency, the raw H.264 video stream of another Lumia running [wp81VidCam](https://github.com/fredericGette/wp81VidCam). The video is decoded by the hardware of the phone.

It behaves like:
```
ffplay -fflags nobuffer -flags low_delay -probesize 32 -analyzeduration 0 -framedrop -vf setpts=0 -f h264 tcp://192.168.1.34:5000
```

Built with **LLVM (clang-cl + lld-link), CMake and Ninja**, without Visual Studio (plain C++ + WRL, no C++/CX, no XAML).

## Usage

On the phone filming (192.168.1.34):
```
wp81vidcam.exe -p 5000
```
Start wp81DxVidPlayer on the other phone. It connects to `192.168.1.34:5000` when it starts, and tries again every 2 s until the server answers. Both phones must be on the same network (Wi-Fi).

- The screen stays in portrait and the video is rotated 90° to the right, so a landscape video (1280x720) fills the height of the portrait screen (480x800), with black bars if the aspect ratios differ. The screen stays on.
- Tap the screen to show or hide the status text:
  ```
  192.168.1.34:5000 connected | 1280x720 | hardware decoder
  in 30  decoded 30  shown 30  dropped 0 fps | 2900 kbit/s
  decode 2/6 ms | to screen 10/25 ms (avg/max)
  ```
  - `in`: frames received, `decoded`: frames out of the decoder, `shown`: frames displayed, `dropped`: frames decoded but replaced by a newer one before the next screen refresh.
  - `decode`: from the reception of the complete frame to its output by the decoder. `to screen`: from the reception of the complete frame to its conversion into the image displayed at the next refresh (≤ 16.7 ms later).
- wp81vidcam serves one client per run: when the connection ends (the app is suspended, or wp81vidcam stops), restart wp81vidcam. The player reconnects by itself, and closes the connection when it's suspended.

The address of the server is in `src/wp81DxVidPlayerMain.h` (`SERVER_IP`, `SERVER_PORT`).

## Latency

![Stopwatch test](stopwatch_test.jpg)

wp81VidCam films a stopwatch on a PC screen, and wp81DxVidPlayer displays it on the Lumia 520 on the left: the PC shows 03:53.034, the phone 03:52.850, so the delay from the camera to the screen of the player is about **185 ms**.

The player takes only a small part of it (status text of the photo): about 3 ms to decode, about 13 ms from the complete frame to the image, at most 16.7 ms until the next refresh of the screen. The rest is before the player: the exposure and the encoding in the camera phone (`cam 48  enc 17` ms in the status line of wp81vidcam), the Wi-Fi, and the refresh of the PC screen.

A frame is decoded as soon as it has arrived: wp81vidcam sends the access unit delimiter of the next frame right after each frame, so the player doesn't wait for the start of the next frame (1/30 s later) as ffplay does. A photo taken before this change showed about 200 ms. One photo varies by a few tens of ms, depending on when the frame was captured and on the refreshes of the two screens.

## How it works

| ffplay option | wp81DxVidPlayer |
|---|---|
| `-probesize 32 -analyzeduration 0` | no analysis of the stream: the frames before the first keyframe with an SPS are dropped, and the size of the video is read from that SPS |
| `-fflags nobuffer` | each frame goes to the decoder as soon as it's complete, and is taken out of the decoder at once: no queue between the socket, the decoder and the screen |
| `-flags low_delay` | low-latency mode of the decoder (`CODECAPI_AVLowLatencyMode`): one frame out for each frame in |
| `-vf setpts=0` | no timestamps, no pacing: the newest decoded frame is displayed at the next screen refresh |
| `-framedrop` | one-frame mailbox between the decoder and the screen: a frame not yet displayed when the next one is decoded is dropped |

- `src/Video/NetStream.cpp`: a thread connects (Winsock, `TCP_NODELAY`) and reads the stream. The client sends nothing, so wp81vidcam selects its raw H.264 stream (Annex-B) after 500 ms.
- `src/Video/H264Parser.cpp` (from [wp81VidPlayer](https://github.com/fredericGette/wp81VidPlayer)): splits the stream into NAL units and frames (access units), and decodes the size of the picture from the SPS. A frame is complete when the start of the next one arrives: as soon as the header of a NAL unit starting a new access unit (delimiter, SPS, PPS, SEI) is received, without waiting for the end of that NAL unit. wp81vidcam sends the access unit delimiter of the next frame right after each frame, so a frame is decoded as soon as its last byte arrives (ffplay waits for the next frame, 1/30 s later). With an older wp81vidcam, which sends the delimiter with the next frame, the player still works, one frame later.
- `src/Video/H264Decoder.cpp`: the **Microsoft H264 Video Decoder MFT** (`msmpeg2vdec.dll`), driven synchronously (`ProcessInput` / `ProcessOutput`) on the network thread. It's given a DXGI device manager (`MFCreateDXGIDeviceManager`, `MFT_MESSAGE_SET_D3D_MANAGER`) on the Direct3D 11 device of the application, so it decodes with DXVA (the video hardware of the Snapdragon), about 2–3 ms per 720p frame on a Lumia 520. The decoded frames stay in video memory.
- `src/Content/VideoRenderer.cpp`: the D3D11 video processor (`ID3D11VideoContext::VideoProcessorBlt`, hardware) converts the decoded surface to a BGRA texture (BT.601 studio range → full range RGB), and Direct2D draws it on the screen, scaled and rotated 90° to the right (the screen is locked in portrait).
- `src/wp81DxVidPlayerMain.cpp`: connects the parts, the statistics, the status text.

### Notes (tested on a Lumia 520)

- The only H.264 decoder of the phone is the one of Microsoft: the Qualcomm decoder (`qcviddecmft8930.dll`, "MPEG-4 Decoder") only decodes MPEG-4 Part 2 and H.263.
- In an AppContainer, `CoCreateInstance` of the decoder fails with `REGDB_E_CLASSNOTREG` (0x80040154): the class factory is taken from `msmpeg2vdec.dll` with `LoadLibraryExW` + `DllGetClassObject`.
- With a D3D manager the decoder only offers the `420O` output type (`DXGI_FORMAT_420_OPAQUE`, texture array of 6 surfaces, `D3D11_BIND_DECODER`): an opaque layout, readable only by the video processor. The output type is negotiated twice: when the input type is set (with the size from the SPS), then on `MF_E_TRANSFORM_STREAM_CHANGE` at the first frame.
- The device is created with `D3D11_CREATE_DEVICE_VIDEO_SUPPORT` and is multithread protected (`ID3D10Multithread`): the decoder uses it from the network thread and from its own threads. Holding the device lock while calling the decoder deadlocks it in `SetOutputType` after the stream change, so only the rendering takes the lock.
- Setting the rotation preference (`DisplayInformation.AutoRotationPreferences`) raises `SizeChanged` synchronously: the window must be given to `DeviceResources` before.
- A few seconds of the stream sometimes arrive at a lower rate and in bursts: that's before the player (the network or Wi-Fi power saving), as described in wp81vidplayer, which sends a UDP datagram every 20 ms to keep the Wi-Fi of the phone awake.

## Deployment

The phone must be developer unlocked. With an SSH server on the phone ([wp81Sshd](https://github.com/fredericGette/wp81Sshd)) and `TH.exe` (copied by [CMD.Injector](https://github.com/fadilfadz01/CMD.Injector_WP8)):
```
scp build/wp81DxVidPlayer_1.0.0.0_ARM.appx user@<phone>:C:/Data/Users/Public/wp81DxVidPlayer.appx
ssh user@<phone> "TH.exe C:\Data\Users\Public\wp81DxVidPlayer.appx -di"
```
To install the same version again, uninstall it first: `TH.exe {6319cec3-4dbe-4fae-b202-dbe11d0ad75f} -u`.

Start it from the app list ("wp81DxVidPlayer"), or remotely with [wp81LaunchApp](https://github.com/fredericGette/wp81LaunchApp): `wp81LaunchApp.exe 6319cec3-4dbe-4fae-b202-dbe11d0ad75f_fkkem3zpb3x42!App` (and `/close` to close it).

The log of the application is in `C:\Data\Users\DefApps\APPDATA\Local\Packages\6319cec3-4dbe-4fae-b202-dbe11d0ad75f_fkkem3zpb3x42\LocalState\log.txt`: decoder setup, connection, and the statistics every second while connected.

## Building

Requirements: LLVM, CMake ≥ 3.20, Ninja, the Windows Phone 8.1 SDK and the VS 2012 WPSDK CRT (see [How to build with VSCode, LLVM, CMake and Ninja](https://github.com/fredericGette/wp81documentation/tree/main/ConsoleApplicationBuilding/vscode#readme)), and Python 3 for the packaging.

```
cd wp81DxVidPlayer
cmake --preset arm32-windows
cmake --build build
```

Output: `build/wp81DxVidPlayer.exe` and `build/wp81DxVidPlayer_1.0.0.0_ARM.appx` (unsigned, like a Visual Studio Debug package, created by `tools/makeappx.py` and validated by `tools/checkappx.py` with the Windows APPX API). No shaders: the video processor and Direct2D do the drawing.

The project comes from the LLVM port of the Visual Studio "DirectX 11 App (Windows Phone 8.1)" template (wp81LlvmDxTest): no C++/CX (WRL instead), no C++ exceptions (fatal errors are logged and end the process), the VS 2012 CRT of the Windows Phone SDK.
