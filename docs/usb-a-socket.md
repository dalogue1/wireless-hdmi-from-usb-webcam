# Adding the USB-A socket to the S31

[← Back to the main page](../README.md)

The webcam plugs into the S31's **high-speed USB host**, which is on two header pins (DM and DP), not on either USB-C port. A short cable with a USB-A socket on one end connects it.

**No soldering:** order the S31-DevKitC **with headers already fitted**, and use a USB-A socket cable that ends in female jumper sockets, such as the **Adafruit 4449** ([Adafruit](https://www.adafruit.com/product/4449), [DigiKey](https://www.digikey.com/en/products/detail/adafruit-industries-llc/4449/11569127)): a 30 cm USB cable cut in half, with a jumper socket on each of its four wires. The four sockets push onto the header pins.

## Wiring

![Adafruit 4449 wires to the S31 header: black to GND, red to +5V (the NC pin after it stays empty), white to DM, green to DP](images/usb-a-wiring.svg)

| Wire | Signal | S31 header pin (silkscreen) | Where |
|:---|:---|:---|:---|
| Red | 5 V to the webcam | **+5V** | left header, second pin from the USB-C end (L30), just before NC |
| Black | ground | **GND** | left header, third pin from the USB-C end (L29) |
| White | D− | **DM** | right header, second pin from the USB-C end (R30) |
| Green | D+ | **DP** | right header, last pin at the USB-C end (R31) |

Go by the names printed on the board. Pin numbers count from the antenna end (pin 1) and are not printed.

* **The last pin on the left, at the USB-C end, is NC** (not connected). +5V is the pin *before* it, so don't put the red wire on the end pin; leave NC empty.

* **D− to DM, D+ to DP.** With the data wires swapped, the webcam isn't found.
* **Red to +5V, never 3V3.** Webcams need 5 V. The board's +5V pin comes from whichever USB-C port is powered.
* **Keep the four wires together** and as short as the case allows; this is a 480 Mbit/s link.

## Check it

Plug a webcam into the socket and power the S31. The [serial log](troubleshooting.md#serial-log) shows the webcam being found, and the LED turns green once the Pi is connected. With nothing plugged in, the remote sends test patterns.

## Soldered version

For a slimmer remote, use an S31 **without** headers (or remove them: pull off the black plastic strips and clip the pins to 1.5 mm or less under the board): cut the four jumper sockets off the 4449 (or cut a USB-A extension cable, keeping the socket end), strip the wires, and solder them to the same four pads with the same colours.

The [case](case.md) has a bottom for each version: the taller **headers** bottom leaves room for the jumper sockets under the board, and the **solder** bottom is about 13 mm tall. Both use the same lid.
