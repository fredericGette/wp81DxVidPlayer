# wp81DxVidPlayer

Windows Phone 8.1 DirectX application playing, with the lowest latency, the live raw H.264 video stream of another Lumia used as a camera by [wp81Agent](https://github.com/fredericGette/wp81Agent) (its stream comes from [wp81VidCam](https://github.com/fredericGette/wp81VidCam)). A menu lists the phones running the camera agent, with their last thumbnail: tap one to play its video. The video is decoded by the hardware of the phone.

It behaves like:
```
ffplay -fflags nobuffer -flags low_delay -probesize 32 -analyzeduration 0 -framedrop -vf setpts=0 -f h264 tcp://192.168.1.34:5000
```

Built with **LLVM (clang-cl + lld-link), CMake and Ninja**, without Visual Studio (plain C++ + WRL, no C++/CX, no XAML).

## Usage

### Menu

![Menu listing the phones running the camera agent](menu.png)

The application always starts on this menu. It lists the phones running the `camera` command of [wp81Agent](https://github.com/fredericGette/wp81Agent), read from the Google Cloud Storage bucket where the agents send their reports and thumbnails. A phone stays in the list as long as it has thumbnails in the bucket, even if its camera is stopped.

- Each row shows the last thumbnail sent by the camera and its time, the name, the state, the age of the last report of the phone, and its address. A camera sends a thumbnail every quarter of an hour while it records. The last camera played has a blue mark.
- Grey name: the camera command isn't active on that phone, so nothing should answer. It can be tapped anyway.
- The list is updated every minute while the menu is displayed, or with *Refresh*. The last list and its thumbnails are saved on the phone: they are displayed at once, and stay usable without internet. The phones must be on the same network (Wi-Fi).
- The menu never connects to a camera, because **playing a camera interrupts its recording** until the end of the video.
- Tap a camera to play it (`<address>:5000`, tried again every 2 s until it answers). Back key: return to the menu; in the menu, leave the application. After a suspension the application goes on where it was.

### Video

- The screen stays in portrait and the video is rotated 90° to the right, so a landscape video (1280x720) fills the height of the portrait screen (480x800), with black bars if the aspect ratios differ. The screen stays on.
- Tap the screen to show or hide the status text (always displayed while there is no picture):
  ```
  lumia-34 192.168.1.34:5000 connected
  1280x720 | hardware decoder
  in 30  decoded 30  shown 30  dropped 0 fps | 2900 kbit/s
  decode 2/6 ms | to screen 10/25 ms (avg/max)
  ```
  - `in`: frames received, `decoded`: frames out of the decoder, `shown`: frames displayed, `dropped`: frames decoded but replaced by a newer one before the next screen refresh.
  - `decode`: from the reception of the complete frame to its output by the decoder. `to screen`: from the reception of the complete frame to its conversion into the image displayed at the next refresh (≤ 16.7 ms later).

### Access key and bucket

The list is private. The application reads it with the key of a Google service account having only `roles/storage.objectViewer` on the bucket, never with the key of wp81Agent, which can write. Copy the JSON key to the phone once the application has been started, as `key.json` in its LocalState folder; it is found at the next update of the list. The name of the bucket goes in `bucket.txt`, in the same folder:
```
scp wp81dxvidplayer-key.json user@<phone>:C:/Data/Users/DefApps/APPDATA/Local/Packages/6319cec3-4dbe-4fae-b202-dbe11d0ad75f_fkkem3zpb3x42/LocalState/key.json
ssh user@<phone> "echo <bucket>> C:\Data\Users\DefApps\APPDATA\Local\Packages\6319cec3-4dbe-4fae-b202-dbe11d0ad75f_fkkem3zpb3x42\LocalState\bucket.txt"
```
Never put the key in the package or in git. An update of the application keeps both files, an uninstallation deletes them. If the phone is lost, delete the key in the Google Cloud console.

## Latency

![Stopwatch test](stopwatch_test.jpg)

wp81VidCam films [fastWatch](https://github.com/fredericGette/fastWatch) on a PC screen, and wp81DxVidPlayer displays it on the Lumia 520 on the left: the PC shows 03:53.034, the phone 03:52.850, so the delay from the camera to the screen of the player is about **185 ms**.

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

- `src/Net/CameraList.cpp`: a thread reads the list with the JSON API of Google Cloud Storage: the folders of `cameras/`, the last name of each `thumbs/` folder, `devices/<id>.json` (address, command, status), and the thumbnails that changed. `src/Net/GoogleToken.cpp` gets the access token (JWT signed by the WinRT cryptography, dated with the clock of the server), `src/Net/Http.cpp` sends the requests (`IXMLHTTPRequest2`).
- `src/Content/MenuRenderer.cpp`: the menu (Direct2D; the thumbnails are decoded and scaled by WIC).
- `src/Video/NetStream.cpp`: a thread connects (Winsock, `TCP_NODELAY`) and reads the stream. Only that thread uses the socket. The client sends nothing, so the camera selects its raw H.264 stream (Annex-B) after 500 ms.
- `src/Video/H264Parser.cpp` (from [wp81VidPlayer](https://github.com/fredericGette/wp81VidPlayer)): splits the stream into NAL units and frames (access units), and decodes the size of the picture from the SPS. A frame is complete when the start of the next one arrives: as soon as the header of a NAL unit starting a new access unit (delimiter, SPS, PPS, SEI) is received, without waiting for the end of that NAL unit. wp81vidcam sends the access unit delimiter of the next frame right after each frame, so a frame is decoded as soon as its last byte arrives (ffplay waits for the next frame, 1/30 s later). With an older wp81vidcam, which sends the delimiter with the next frame, the player still works, one frame later.
- `src/Video/H264Decoder.cpp`: the **Microsoft H264 Video Decoder MFT** (`msmpeg2vdec.dll`), driven synchronously (`ProcessInput` / `ProcessOutput`) on the network thread. It's given a DXGI device manager (`MFCreateDXGIDeviceManager`, `MFT_MESSAGE_SET_D3D_MANAGER`) on the Direct3D 11 device of the application, so it decodes with DXVA (the video hardware of the Snapdragon), about 2–3 ms per 720p frame on a Lumia 520. The decoded frames stay in video memory.
- `src/Content/VideoRenderer.cpp`: the D3D11 video processor (`ID3D11VideoContext::VideoProcessorBlt`, hardware) converts the decoded surface to a BGRA texture (BT.601 studio range → full range RGB), and Direct2D draws it on the screen, scaled and rotated 90° to the right (the screen is locked in portrait).
- `src/wp81DxVidPlayerMain.cpp`: menu or video, connects the parts, the statistics, the status text.

### Notes (tested on a Lumia 520)

- The only H.264 decoder of the phone is the one of Microsoft: the Qualcomm decoder (`qcviddecmft8930.dll`, "MPEG-4 Decoder") only decodes MPEG-4 Part 2 and H.263.
- In an AppContainer, `CoCreateInstance` of the decoder fails with `REGDB_E_CLASSNOTREG` (0x80040154): the class factory is taken from `msmpeg2vdec.dll` with `LoadLibraryExW` + `DllGetClassObject`.
- With a D3D manager the decoder only offers the `420O` output type (`DXGI_FORMAT_420_OPAQUE`, texture array of 6 surfaces, `D3D11_BIND_DECODER`): an opaque layout, readable only by the video processor. The output type is negotiated twice: when the input type is set (with the size from the SPS), then on `MF_E_TRANSFORM_STREAM_CHANGE` at the first frame.
- The device is created with `D3D11_CREATE_DEVICE_VIDEO_SUPPORT` and is multithread protected (`ID3D10Multithread`): the decoder uses it from the network thread and from its own threads. Holding the device lock while calling the decoder deadlocks it in `SetOutputType` after the stream change, so only the rendering takes the lock.
- Setting the rotation preference (`DisplayInformation.AutoRotationPreferences`) raises `SizeChanged` synchronously: the window must be given to `DeviceResources` before.
- Closing a socket from another thread during its `recv` raises an invalid handle exception (0xC0000008), which ends the application.
- `ID2D1Bitmap::GetSize` (a structure returned by a COM method) gives wrong values with clang: the size is kept apart.
- `msxml6.lib` can't be linked by lld (objects compiled with /GL): the CLSID is declared in `Http.cpp`.
- A few seconds of the stream sometimes arrive at a lower rate and in bursts: that's before the player (the network or Wi-Fi power saving), as described in wp81vidplayer, which sends a UDP datagram every 20 ms to keep the Wi-Fi of the phone awake.

## Deployment

The phone must be developer unlocked. With an SSH server on the phone ([wp81Sshd](https://github.com/fredericGette/wp81Sshd)) and `TH.exe` (copied by [CMD.Injector](https://github.com/fadilfadz01/CMD.Injector_WP8)):
```
scp build/wp81DxVidPlayer_1.1.1.0_ARM.appx user@<phone>:C:/Data/Users/Public/wp81DxVidPlayer.appx
ssh user@<phone> "TH.exe C:\Data\Users\Public\wp81DxVidPlayer.appx -di"
```
To update, increase the version in `package/AppxManifest.xml` and close the application. To install the same version again, uninstall it first (this deletes the key, the bucket name and the saved list): `TH.exe {6319cec3-4dbe-4fae-b202-dbe11d0ad75f} -u`.

Start it from the app list ("wp81DxVidPlayer"), or remotely with [wp81LaunchApp](https://github.com/fredericGette/wp81LaunchApp): `wp81LaunchApp.exe 6319cec3-4dbe-4fae-b202-dbe11d0ad75f_fkkem3zpb3x42!App` (and `/close` to close it).

The log of the application is in `C:\Data\Users\DefApps\APPDATA\Local\Packages\6319cec3-4dbe-4fae-b202-dbe11d0ad75f_fkkem3zpb3x42\LocalState\log.txt`: decoder setup, connection, and the statistics every second while connected.

## Building

Requirements: LLVM, CMake ≥ 3.20, Ninja, the Windows Phone 8.1 SDK and the VS 2012 WPSDK CRT (see [DirectX application creation with vscode](https://github.com/fredericGette/wp81documentation/blob/main/DirectXApplicationBuilding/vscode/README.md)), and Python 3 for the packaging.

```
cd wp81DxVidPlayer
cmake --preset arm32-windows
cmake --build build
```

Output: `build/wp81DxVidPlayer.exe` and `build/wp81DxVidPlayer_1.1.1.0_ARM.appx` (unsigned, like a Visual Studio Debug package, created by `tools/makeappx.py` and validated by `tools/checkappx.py` with the Windows APPX API). No shaders: the video processor and Direct2D do the drawing.

