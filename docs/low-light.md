# Low light and night viewing

[← Back to the main page](../README.md)

## Why the picture slows to 15 fps in a dim box

A nest box is dark inside. Most webcams, the Logitech C920 included, lengthen each frame's exposure to brighten a dim scene, and to do that they drop from 30 to 15 frames a second. The link and the Pi are fine: the remote's serial log shows it as `cam in 15.0 fps` on the `[stat]` lines, and it goes back to 30 with more light.

What to do, gentlest first:

* **Accept it.** 15 fps is plenty for a nest box.
* **`fixed_fps = 1`** in the remote's [`CONFIG.TXT`](settings.md#remote-configtxt) asks the webcam to keep 30 fps; the picture gets darker instead. Some webcams ignore it.
* **Add infrared light**, below, for a view in the dark that the birds can't see.

## Infrared for night viewing

Birds can't see infrared, so it's the usual way to light a nest box at night. Avoid white light at night: a lit nest box can disturb the birds or make them leave. If you add a white LED for daytime, keep it dim and put it on a timer.

### The camera

The C920 has an infrared-blocking filter behind its lens, so as sold it sees almost nothing of an IR LED. With the filter removed:

* at night, lit by IR only, the picture is black and white (often slightly pink);
* in daylight it's still in colour, but pinkish and washed out, because daylight carries IR too.

Removing the filter means opening the camera, and it's a one-way change. This video shows the whole job clearly: [Removing IR filter from Logitech C920](https://www.youtube.com/watch?v=eoMUJxUo4d8&t=824s). Wear eye protection and keep dust off the sensor.

A webcam sold as "night vision" or "day/night" (with a switchable IR-cut filter) avoids the modification and keeps true daytime colour. Check that it sends H.264, or at least MJPEG at 720p.

### The LED

Use **850 nm** LEDs: cameras are two to three times more sensitive there than at 940 nm (the kind in TV remotes, which also work, just dimmer). Run them from 5 V (a USB supply, or the S31's 5V pin) through a resistor:

| LEDs | Current | Resistor |
|:---|:---|:---|
| 1 × 5 mm 850 nm | 20 mA | 180 Ω |
| 2 in series | 20 mA | 100 Ω |
| 1, brighter | 50 mA | 68 Ω, ½ W (check the LED is rated for it) |

Resistor = (5 V − LED voltage) ÷ current; IR LEDs drop about 1.3–1.7 V, so check the datasheet. For 1 W or 3 W LEDs use a constant-current driver, not a resistor.

You can't see IR, but most phone front cameras can: the LED glows purple on the phone's screen.

The LED isn't needed in daylight. A light sensor or a timer can switch it on only after dark.
