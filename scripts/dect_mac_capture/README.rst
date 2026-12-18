DECT MAC capture for Wireshark
##############################

The DECT PHY MAC sample library can copy the PHY header and MAC PDU of every received and transmitted frame to a UART.
The :file:`dect_mac_capture.py` script converts that stream to a pcap file, which Wireshark decodes with its DECT NR+ dissectors.

Requirements
************

* Wireshark with the ``dect_nr`` and ``dect_nr_tap`` dissectors (Wireshark 4.6 or later).
  The layouts below differ in which Wireshark versions decode them fully.
* Python 3 and ``pyserial`` (``pip install -r requirements.txt``).
* An nRF91 Series DK.
  The capture uses the second virtual COM port (``uart1``).

Building the device image
*************************

Add the ``nrf91-dect-mac-capture-uart`` snippet to the build.
With sysbuild, the snippet is passed to the image, for example for the DECT shell sample:

.. code-block:: console

   west build -p -b nrf9151dk/nrf9151/ns -- -DEXTRA_CONF_FILE="overlay-phy-mac-sample.conf" -Ddect_shell_SNIPPET=nrf91-dect-mac-capture-uart

The snippet enables ``CONFIG_DECT_PHY_MAC_SAMPLE_CAPTURE`` and ``uart1`` at 1 Mbaud with hardware flow control.

The capture cannot be combined with the UART backend of the modem trace.
The build stops with an error if the ``nrf91-modem-trace-uart`` snippet or ``CONFIG_NRF_MODEM_LIB_TRACE_BACKEND_UART`` is used together with the capture.

Capturing
*********

Find the second COM port of the DK and write a pcap file:

.. code-block:: console

   python dect_mac_capture.py COM5 -o capture.pcap

To view the frames live, write to standard output and pipe it to Wireshark.
Use ``cmd.exe`` on Windows, because PowerShell changes binary data in pipes:

.. code-block:: console

   cmd /c 'python dect_mac_capture.py COM48 -o - | "C:\Program Files\Wireshark\Wireshark.exe" -k -i -'

Capture layouts
***************

The ``--layout`` option selects the link type and the metadata written before each frame.

``nr``
   Link type ``DLT_DECT_NR`` (301).
   Each packet is the 10-byte physical header field followed by the MAC PDU, with a 5-byte type 1 header padded with zeros.
   There is no metadata, so the capture has no direction, channel, RSSI, SNR or modem time.
   Wireshark decodes the frames directly with the ``dect_nr`` dissector.
   Use this layout when you only need to read the MAC messages.

``tap`` (default)
   Link type ``DLT_DECT_NR_TAP`` (304).
   The packet starts with an 8-byte TAP header and 8-byte metadata entries, followed by the same frame as in the ``nr`` layout, with the physical header field at its real length (5 or 10 bytes).
   The TAP metadata is added by the script and is not sent over the air.
   The layout is the one that Wireshark's ``dect_nr_tap`` dissector reads: the header holds the length of the entries in bytes, and each entry has a length field.

   The script writes these entries:

   .. list-table::
      :header-rows: 1

      * - Entry type
        - Name
        - Content
      * - 1
        - Data type
        - Length of the physical header field and whether a MAC PDU is present
      * - 2
        - Header status
        - Status of the physical header from the modem
      * - 3 and 4
        - PCC RSSI-2 and SNR
        - Signal quality of the physical header (RX only)
      * - 5 and 6
        - PDC RSSI-2 and SNR
        - Signal quality of the MAC PDU (RX frames with MAC PDU only)
      * - 7
        - Transaction ID
        - Links the physical header and the MAC PDU of a frame
      * - 8
        - Channel
        - Carrier of the frame
      * - 9
        - Trace line
        - Capture sequence number, which the script counts for each frame
      * - 10 and 11
        - Modem time, high and low
        - Modem time in ticks (69.12 MHz) of the frame start
      * - 12
        - Direction
        - 1 for a transmitted frame, 0 for a received frame

   The entry types 10 to 12 were added to Wireshark in October 2026.
   An older Wireshark, for example 4.7.3, shows them as ``Unknown TLV`` with an expert warning.
   The rest of the packet decodes normally.
   Use a newer development build to see the modem time and the direction, or use the ``nr`` layout.

``spec``
   Link type 304 with the header layout of the DSR ``dect-nr-tap`` README: the header holds the number of entries, and the second field of each entry is reserved.
   Wireshark does not decode this layout.
   It reads the header as the length in bytes and the reserved field as the entry length, so the entries and the frame show as undecoded data.
   Do not use this layout with Wireshark.

The capture limits
******************

* Received frames are captured when the PDC arrives, or after 50 ms for a frame without PDC, such as a frame addressed to another device.
* Transmitted frames are captured when they are handed to the modem.
  A transmission that the modem does not send, for example because of a failed listen before talk check, still appears in the capture.
* The FT sends a HARQ response with the ACK or NACK left to the modem, which sets it from the reception result of the frame it answers.
  The capture holds the response until that result is known from the receive events of the answered frame, and then sets the ACK or NACK in the captured header.
  The value is the result that the modem should have used, not a read-back of the bits on air.
  If the result does not arrive within 50 ms, the response is captured with the NACK that the MAC wrote.
* The timestamps in the pcap file are the host receive times.
  The modem time is in the metadata.
* The device drops frames when the UART cannot keep up.
  The script prints the number of lost frames.
* With security enabled, the MAC PDU payload is encrypted in the capture, as it is on air.
  See `Viewing secured frames`_.

Viewing secured frames
**********************

The MAC security header fields stay in clear text, so Wireshark decodes them without a key.
They are the security field of the MAC header, the MAC Security Info IE with the key index, IV type and HPC, and the MIC.
Wireshark decrypts the rest of the PDU if it has the cipher key.

To decrypt the payload, set the same key as the devices use:

1. Open :guilabel:`Edit` > :guilabel:`Preferences` > :guilabel:`Protocols` > :guilabel:`DECT NR+`.
#. Enter the 32 hexadecimal characters of the cipher key in :guilabel:`Cipher Key 0`.
   The stack uses key index 0.
   The key is the value of ``--sec_cipher_key`` in the ``dect sett`` command.
   Without that option, the devices use the key ``4A7573744164656661756C7421212121``.

You can also give the key on the command line:

.. code-block:: console

   wireshark -o dect_nr.cipher_key_0:<CIPHER_32_HEX> capture.pcap

To check that the frames were encrypted on air, open the capture with a wrong or an empty key.
The payload of a secured frame then shows as ``MAC Security Info IE`` followed by a malformed packet, and the higher layers, for example ICMPv6, no longer decode.
Wireshark does not verify the MIC, because it has no integrity key.

Decoding the Configuration Data Distribution messages
*****************************************************

Wireshark shows the Configuration Data Distribution (CDD) messages as CVG Data EP IEs with the endpoint ``0x8004`` (request) or ``0x8005`` (content), but it does not decode their payload.
The ``dect_nr_cdd.lua`` script in this folder decodes both payloads.

To load it for one session, run:

.. code-block:: console

   wireshark -X lua_script:dect_nr_cdd.lua capture.pcap

To load it always, copy the file to the Wireshark personal Lua plugins folder (:guilabel:`Help` > :guilabel:`About Wireshark` > :guilabel:`Folders`).

The script follows ETSI TS 103 636-5 V2.2.1, clause C.3.1 (Configuration Data Request PDU) and clause C.3.2 (Configuration Data Content PDU).
It decodes the CDC data item with the EP address ``0x8003`` as the IPv6 Control and IPv6 Address elements of ETSI TS 103 874-3 V1.2.1, Annex A, and the Nordic data item with the EP address ``0xA010`` as the sink long RD ID.
A capture from a build that predates the Annex A encoding shows the profile as malformed elements.

The same script also decodes the TAP entries 10 to 12 (modem time and direction) that Wireshark builds without those entries show as ``Unknown TLV``.
They appear in a ``DECT NR+ TAP extension`` tree, with the fields ``dect_tap_ext.dir`` (``TX`` or ``RX``), ``dect_tap_ext.tx``, ``dect_tap_ext.modem_ticks`` and ``dect_tap_ext.modem_time`` (seconds).
To show them as columns, right-click a field and select :guilabel:`Apply as Column`.

Decoding the sink source routing downlink data
**********************************************

The sink sends downlink data, for example a ping reply, as a DLC PDU of IE type 6 (service type 1 followed by DLC extension headers).
Large replies are segmented over several MAC PDUs.
Wireshark does not reassemble these segments and shows the payload bytes of the last segment as DLC extension headers.

The same ``dect_nr_cdd.lua`` script reassembles the segments and decodes the extension headers (Next Hop, Route and CVG).
It passes the CVG payload to the Wireshark 6LoWPAN, IPv6 and ICMPv6 dissectors.
The last segment then shows, for example, ``Echo (ping) reply`` in the :guilabel:`Info` column, followed by ``[SSR to <destination>, DLC SN <n>, <bytes> bytes]``.
The first segments show ``continues in a later frame``.

Use the following display filters:

* ``icmpv6.type == 129`` finds the ping replies, and ``icmpv6.type == 128`` finds the requests.
  The ``icmpv6.resptime`` field gives the time between a request and its reply.
* ``dect_ssr`` finds all frames that the script reassembled.

A ``Bad checksum`` warning on a decompressed ICMPv6 packet means that Wireshark does not know the 6LoWPAN context of the destination prefix.
Set the prefix in :guilabel:`Edit` > :guilabel:`Preferences` > :guilabel:`Protocols` > :guilabel:`6LoWPAN`, or add ``-o 6lowpan.context1:<prefix>/64`` to the command line.

If the capture lacks an earlier segment, the script shows ``Earlier segments of this SDU are not in the capture`` on the last segment.
A frame that the capture device dropped causes this, so check for ``device dropped`` messages in the output of ``dect_mac_capture.py``.
