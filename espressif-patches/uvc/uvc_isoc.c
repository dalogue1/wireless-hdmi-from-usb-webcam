/*
 * SPDX-FileCopyrightText: 2024-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdbool.h>
#include <string.h> // For memcpy

#include "esp_log.h"

#include "uvc_stream.h" // For uvc_host_stream_pause()
#include "uvc_types_priv.h"
#include "uvc_check_priv.h"
#include "uvc_frame_priv.h"
#include "uvc_critical_priv.h"

static const char *TAG = "uvc-isoc";

/**
 * @brief Callback function for handling Isochronous USB transfers from a UVC camera.
 *
 * This function processes isochronous transfer packets, which may contain video frame data. The following key points
 * are handled in the transfer:
 *
 * - **Start of Frame (SoF)**: Detected by a change in Frame ID, which toggles between 0 and 1.
 * - **End of Frame (EoF)**: Signaled in the packet header.
 * - **Transfer Characteristics**:
 *   - **No CRC**: Data corruption is possible.
 *   - **No ACK**: Packets can be missed.
 *   - **Packet Header**: Each packet includes a header used to detect errors, missed packets, and other issues.
 *
 * The callback performs the following tasks:
 * 1. Checks the status of each isochronous packet and handles various USB transfer statuses (e.g., completed,
 *    error, device disconnected).
 * 2. Parses packet headers to detect the start of new frames, handles errors, and manages frame buffers.
 * 3. Aggregates valid data into a frame buffer, ensuring no buffer overflow occurs.
 * 4. Signals the end of a frame and invokes user-defined callbacks if necessary.
 *
 * @param[in] transfer Pointer to the completed USB transfer structure.
 */
// wireless-hdmi-from-usb-webcam: counters read by the sketch (see uvc_dbg.h)
volatile uint32_t uvc_dbg[16];
// First packets after uvc_dbg_samples_reset(): length, status and the first 4 bytes.
typedef struct { uint16_t len; uint8_t status; uint8_t slot; uint8_t b[4]; } uvc_dbg_sample_t;
volatile uvc_dbg_sample_t uvc_dbg_samples[64];
volatile uint32_t uvc_dbg_nsamples;
enum { D_XFER, D_PKT_OK, D_PKT_ERR, D_PKT_OVF, D_PKT_STALL, D_PKT_SKIP, D_BAD_HDR, D_ERR_BIT,
       D_FRAMES_OK, D_FRAMES_SKIPPED, D_SUBMIT_FAIL, D_SUBMIT_LAST_ERR, D_ZLP, D_BYTES };
void isoc_transfer_callback(usb_transfer_t *transfer)
{
    uvc_dbg[D_XFER]++;
    ESP_LOGD(TAG, "%s", __FUNCTION__);
    uvc_stream_t *uvc_stream = (uvc_stream_t *)transfer->context;

    // USB_TRANSFER_STATUS_NO_DEVICE is set in transfer->status.
    // Other error codes are saved in status of each ISOC packet descriptor
    if (transfer->status == USB_TRANSFER_STATUS_NO_DEVICE) {
        ESP_ERROR_CHECK(uvc_host_stream_pause(uvc_stream)); // This should never fail
    }

    if (!UVC_ATOMIC_LOAD(uvc_stream->dynamic.streaming)) {
        return; // If the streaming was turned off, we don't have to do anything
    }

    const uint8_t *payload = transfer->data_buffer;
    for (int i = 0; i < transfer->num_isoc_packets; i++) {
        usb_isoc_packet_desc_t *isoc_desc = &transfer->isoc_packet_desc[i];

        if (uvc_dbg_nsamples < 64 && (isoc_desc->actual_num_bytes || isoc_desc->status)) {
            volatile uvc_dbg_sample_t *sm = &uvc_dbg_samples[uvc_dbg_nsamples++];
            sm->len = isoc_desc->actual_num_bytes; sm->status = isoc_desc->status; sm->slot = i;
            for (int k = 0; k < 4; k++) sm->b[k] = isoc_desc->actual_num_bytes > k ? payload[k] : 0;
        }
        // Check USB status
        switch (isoc_desc->status) {
        case USB_TRANSFER_STATUS_COMPLETED:
            uvc_dbg[D_PKT_OK]++;
            uvc_dbg[D_BYTES] += isoc_desc->actual_num_bytes;
            break;
        case USB_TRANSFER_STATUS_NO_DEVICE:
        case USB_TRANSFER_STATUS_CANCELED:
            ESP_ERROR_CHECK(uvc_host_stream_pause(uvc_stream)); // This should never fail
            return; // No need to process the rest
        case USB_TRANSFER_STATUS_ERROR:
        case USB_TRANSFER_STATUS_OVERFLOW:
        case USB_TRANSFER_STATUS_STALL:
            if (isoc_desc->status == USB_TRANSFER_STATUS_OVERFLOW) uvc_dbg[D_PKT_OVF]++;
            else if (isoc_desc->status == USB_TRANSFER_STATUS_STALL) uvc_dbg[D_PKT_STALL]++;
            else uvc_dbg[D_PKT_ERR]++;
            ESP_LOGW(TAG, "usb err %d", isoc_desc->status);
            uvc_stream->single_thread.skip_current_frame = true;
            goto next_isoc_packet; // Data corrupted

        case USB_TRANSFER_STATUS_TIMED_OUT:
        case USB_TRANSFER_STATUS_SKIPPED:
            uvc_dbg[D_PKT_SKIP]++;
            goto next_isoc_packet; // Skipped and timed out ISOC transfers are not an issue
        default:
            assert(false);
        }

        // Check for start of new frame
        const uvc_payload_header_t *payload_header = (const uvc_payload_header_t *)payload;
        if (!uvc_frame_payload_header_validate(payload_header, isoc_desc->actual_num_bytes)) {
            if (isoc_desc->actual_num_bytes != 0) uvc_dbg[D_BAD_HDR]++;
            ESP_LOGD(TAG, "invalid UVC payload header, %02x, %02x, len:%d", payload[0], payload[1], isoc_desc->actual_num_bytes);
            if (isoc_desc->actual_num_bytes != 0) {
                // Only skip the frame if we received some data (otherwise it's just an empty packet, which is not an issue by itself)
                uvc_stream->single_thread.skip_current_frame = true;
            }
            goto next_isoc_packet;
        }

        // Derive payload data pointer/length once and reuse below
        const uint8_t *payload_data = payload + payload_header->bHeaderLength;
        const size_t payload_data_len = isoc_desc->actual_num_bytes - payload_header->bHeaderLength;

        if (payload_data_len == 0) {
            // Header only. Cameras often send End-of-Frame this way, so only skip
            // it when it marks nothing (wireless-hdmi-from-usb-webcam fix).
            uvc_dbg[D_ZLP]++;
            if (!payload_header->bmHeaderInfo.end_of_frame) {
                goto next_isoc_packet;
            }
        }

#ifdef CONFIG_UVC_CHECK_PAYLOAD_HEADER_ERR
        // Check for error flag
        if (payload_header->bmHeaderInfo.error) {
            uvc_dbg[D_ERR_BIT]++;
            ESP_LOGW(TAG, "frame error");
            uvc_stream->single_thread.skip_current_frame = true;
        }
#endif // CONFIG_UVC_CHECK_PAYLOAD_HEADER_ERR

        const bool start_of_frame = (uvc_stream->single_thread.current_frame_id != payload_header->bmHeaderInfo.frame_id);
        if (start_of_frame) {
            /* A frame still open at the frame-ID toggle means the camera sent no EoF.
             * Deliver it here, while skip_current_frame still describes it. */
            UVC_ENTER_CRITICAL();
            uvc_host_frame_t *unterminated_frame = uvc_stream->dynamic.current_frame;
            uvc_stream->dynamic.current_frame = NULL;
            const bool invoke_unterminated_cb = (uvc_stream->dynamic.streaming && uvc_stream->constant.frame_cb &&
                                                 unterminated_frame && !uvc_stream->single_thread.skip_current_frame);
            UVC_EXIT_CRITICAL();

            if (unterminated_frame) {
                bool return_frame = true;
                if (invoke_unterminated_cb) {
                    return_frame = uvc_stream->constant.frame_cb(unterminated_frame, uvc_stream->constant.cb_arg);
                }
                if (return_frame) {
                    uvc_host_frame_return(uvc_stream, unterminated_frame);
                }
            }

            // We detected start of new frame. Update Frame ID and start fetching this frame
            uvc_stream->single_thread.current_frame_id   = payload_header->bmHeaderInfo.frame_id;
#ifdef CONFIG_UVC_CHECK_PAYLOAD_HEADER_ERR
            uvc_stream->single_thread.skip_current_frame = payload_header->bmHeaderInfo.error;
#else
            uvc_stream->single_thread.skip_current_frame = false;
#endif // CONFIG_UVC_CHECK_PAYLOAD_HEADER_ERR

            // Check mjpeg frame start
            if (uvc_stream->dynamic.vs_format.format == UVC_VS_FORMAT_MJPEG && payload_data_len >= 2 &&
                    (payload_data[0] != JPEG_MARKER || payload_data[1] != JPEG_SOI)) {
                // We received frame with invalid frame, skip this frame
                uvc_stream->single_thread.skip_current_frame = true;
                ESP_LOGW(TAG, "invalid MJPEG SOI");
            }

            // Get free frame buffer for this new frame
            UVC_ENTER_CRITICAL();
            const bool need_new_frame = (uvc_stream->dynamic.streaming && !uvc_stream->dynamic.current_frame);
            if (need_new_frame) {
                UVC_EXIT_CRITICAL();
                uvc_stream->dynamic.current_frame = uvc_frame_get_empty(uvc_stream);
                if (uvc_stream->dynamic.current_frame == NULL) {
                    // There is no free frame buffer now, skipping this frame
                    uvc_stream->single_thread.skip_current_frame = true;

                    // Inform the user about the underflow
                    uvc_host_stream_callback_t stream_cb = uvc_stream->constant.stream_cb;
                    if (stream_cb) {
                        const uvc_host_stream_event_data_t event = {
                            .type = UVC_HOST_FRAME_BUFFER_UNDERFLOW,
                        };
                        stream_cb(&event, uvc_stream->constant.cb_arg);
                    }
                    goto next_isoc_packet;
                }
            } else {
                // Streaming was stopped in the meantime: no buffer to write this payload into
                UVC_EXIT_CRITICAL();
                uvc_stream->single_thread.skip_current_frame = true;
            }
        }

        // Add received data to frame buffer
        if (payload_data_len && !uvc_stream->single_thread.skip_current_frame) {
            uvc_host_frame_t *current_frame = UVC_ATOMIC_LOAD(uvc_stream->dynamic.current_frame);

            esp_err_t ret = uvc_frame_add_data(current_frame, payload_data, payload_data_len);
            if (ret != ESP_OK) {
                // Frame buffer overflow, skip this frame
                uvc_stream->single_thread.skip_current_frame = true;

                // Inform the user about the overflow
                uvc_host_stream_callback_t stream_cb = uvc_stream->constant.stream_cb;
                if (stream_cb) {
                    const uvc_host_stream_event_data_t event = {
                        .type = UVC_HOST_FRAME_BUFFER_OVERFLOW,
                    };
                    stream_cb(&event, uvc_stream->constant.cb_arg);
                }
                goto next_isoc_packet;
            }
        }

        // End of Frame. Pass the frame to user
        if (payload_header->bmHeaderInfo.end_of_frame) {
            bool return_frame = true; // In case streaming is stopped ATM, we must return the frame

            // Check if the user did not stop the stream in the meantime
            UVC_ENTER_CRITICAL();
            uvc_host_frame_t *this_frame = uvc_stream->dynamic.current_frame;
            uvc_stream->dynamic.current_frame = NULL; // Stop writing more data to this frame

            // Determine if we should invoke the frame callback:
            // Only invoke the callback if streaming is active, a frame callback exists,
            // and we have a valid frame to pass to the user.
            const bool invoke_fb_callback = (uvc_stream->dynamic.streaming && uvc_stream->constant.frame_cb && this_frame && !uvc_stream->single_thread.skip_current_frame);
            UVC_EXIT_CRITICAL();

            if (invoke_fb_callback) {
                uvc_dbg[D_FRAMES_OK]++;
                return_frame = uvc_stream->constant.frame_cb(this_frame, uvc_stream->constant.cb_arg);
            } else {
                uvc_dbg[D_FRAMES_SKIPPED]++;
            }
            if (return_frame) {
                // The user has processed the frame in his callback, return it back to empty queue
                uvc_host_frame_return(uvc_stream, this_frame);
            }
        }
next_isoc_packet:
        payload += isoc_desc->num_bytes;
        continue;
    }

    if (UVC_ATOMIC_LOAD(uvc_stream->dynamic.streaming)) {
        esp_err_t sr = usb_host_transfer_submit(transfer); // Restart the transfer
        if (sr != ESP_OK) { uvc_dbg[D_SUBMIT_FAIL]++; uvc_dbg[D_SUBMIT_LAST_ERR] = (uint32_t)sr; }
    }
}
