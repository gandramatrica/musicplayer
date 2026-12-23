#include <string.h>
#include "esp_timer.h"
#include "audio_log.h"
#include "audio_mp3.h"

static const char *TAG = "mp3";
static int s_mp3_bad_frames = 0;
static size_t s_mp3_skipped = 0;
static bool s_mp3_got_frame = false;
static int64_t s_mp3_last_error_log_us = 0;

void mp3_decode_reset_errors(void)
{
    s_mp3_bad_frames = 0;
    s_mp3_skipped = 0;
    s_mp3_got_frame = false;
}

void mp3_seek_to_audio(FILE *fp)
{
    uint8_t hdr[10];

    if (fp == NULL) {
        return;
    }
    if (fseek(fp, 0, SEEK_SET) != 0) {
        return;
    }
    if (fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr)) {
        fseek(fp, 0, SEEK_SET);
        return;
    }
    if (hdr[0] == 'I' && hdr[1] == 'D' && hdr[2] == '3') {
        uint32_t size = ((uint32_t)(hdr[6] & 0x7f) << 21) |
                        ((uint32_t)(hdr[7] & 0x7f) << 14) |
                        ((uint32_t)(hdr[8] & 0x7f) << 7) |
                        ((uint32_t)(hdr[9] & 0x7f));
        long skip = 10 + (long)size;
        if (hdr[5] & 0x10) {
            skip += 10;
        }
        if (skip < 10 || fseek(fp, skip, SEEK_SET) != 0) {
            fseek(fp, 0, SEEK_SET);
        }
        return;
    }
    fseek(fp, 0, SEEK_SET);
}

bool is_mp3(FILE *fp) {
    bool is_mp3_file = false;

    fseek(fp, 0, SEEK_SET);

    // see https://en.wikipedia.org/wiki/List_of_file_signatures
    uint8_t magic[3];
    if(sizeof(magic) == fread(magic, 1, sizeof(magic), fp)) {
        if((magic[0] == 0xFF) &&
            (magic[1] == 0xFB))
        {
            is_mp3_file = true;
        } else if((magic[0] == 0xFF) &&
                  (magic[1] == 0xF3))
        {
            is_mp3_file = true;
        } else if((magic[0] == 0xFF) &&
                  (magic[1] == 0xF2))
        {
            is_mp3_file = true;
        } else if((magic[0] == 0x49) &&
                  (magic[1] == 0x44) &&
                  (magic[2] == 0x33)) /* 'ID3' */
        {
            fseek(fp, 0, SEEK_SET);

            /* Get ID3 head */
            mp3_id3_header_v2_t tag;
            if (sizeof(mp3_id3_header_v2_t) == fread(&tag, 1, sizeof(mp3_id3_header_v2_t), fp)) {
                if (memcmp("ID3", (const void *) &tag, sizeof(tag.header)) == 0) {
                    is_mp3_file = true;
                }
            }
        }
    }

    // seek back to the start of the file to avoid
    // missing frames upon decode
    fseek(fp, 0, SEEK_SET);

    return is_mp3_file;
}

/**
 * @return true if data remains, false on error or end of file
 */
DECODE_STATUS decode_mp3(HMP3Decoder mp3_decoder, FILE *fp, decode_data *pData, mp3_instance *pInstance) {
    MP3FrameInfo frame_info;

    if (pInstance->read_ptr < pInstance->data_buf ||
        pInstance->read_ptr > pInstance->data_buf + pInstance->bytes_in_data_buf) {
        ESP_LOGW(TAG, "MP3 read pointer left the buffer, resyncing");
        pInstance->read_ptr = pInstance->data_buf;
        pInstance->bytes_in_data_buf = 0;
    }

    size_t unread_bytes = pInstance->bytes_in_data_buf - (pInstance->read_ptr - pInstance->data_buf);

    /* somewhat arbitrary trigger to refill buffer - should always be enough for a full frame */
    if (unread_bytes < 1.25 * MAINBUF_SIZE && !pInstance->eof_reached) {
        uint8_t *write_ptr = pInstance->data_buf + unread_bytes;
        size_t free_space = pInstance->data_buf_size - unread_bytes;

    	/* move last, small chunk from end of buffer to start,
           then fill with new data */
        memmove(pInstance->data_buf, pInstance->read_ptr, unread_bytes);

        long pos_before = ftell(fp);
        size_t nRead = fread(write_ptr, 1, free_space, fp);
        long pos_after = ftell(fp);

        pInstance->bytes_in_data_buf = unread_bytes + nRead;
        pInstance->read_ptr = pInstance->data_buf;

        if (nRead > 0 && pos_before >= 0 && pos_after == pos_before) {
            ESP_LOGW(TAG, "MP3 file position did not advance, stopping track");
            return DECODE_STATUS_DONE;
        }

        if ((nRead == 0) || feof(fp)) {
            pInstance->eof_reached = true;
        }

        LOGI_2("pos %ld, nRead %d, eof %d", ftell(fp), nRead, pInstance->eof_reached);

        unread_bytes = pInstance->bytes_in_data_buf;
    }

    LOGI_3("data_buf 0x%p, read 0x%p", pInstance->data_buf, pInstance->read_ptr);

    if(unread_bytes == 0) {
        LOGI_1("unread_bytes == 0, status done");
        return DECODE_STATUS_DONE;
    }

    /* Find MP3 sync word from read buffer */
    int offset = MP3FindSyncWord(pInstance->read_ptr, unread_bytes);

    LOGI_2("unread %d, total %d, offset 0x%x(%d)",
            unread_bytes, pInstance->bytes_in_data_buf, offset, offset);

    if (offset >= 0) {
        COMPILE_3(int starting_unread_bytes = unread_bytes);
        uint8_t *read_ptr = pInstance->read_ptr + offset; /*!< Data start point */
        uint8_t *frame_start = read_ptr;
        unread_bytes -= offset;
        LOGI_3("read 0x%p, unread %d", read_ptr, unread_bytes);
        int mp3_dec_err = MP3Decode(mp3_decoder, &read_ptr, (int*)&unread_bytes, reinterpret_cast<int16_t *>(pData->samples), 
0);

        pInstance->read_ptr = read_ptr;

        if(mp3_dec_err == ERR_MP3_NONE) {
            s_mp3_bad_frames = 0;
            s_mp3_skipped = 0;
            s_mp3_got_frame = true;
            /* Get MP3 frame info */
            MP3GetLastFrameInfo(mp3_decoder, &frame_info);

            pData->fmt.sample_rate = frame_info.samprate;
            pData->fmt.bits_per_sample = frame_info.bitsPerSample;
            pData->fmt.channels = frame_info.nChans;

            pData->frame_count = (frame_info.outputSamps / frame_info.nChans);

            LOGI_3("mp3: channels %d, sr %d, bps %d, frame_count %d, processed %d",
                pData->fmt.channels,
                pData->fmt.sample_rate,
                pData->fmt.bits_per_sample,
                frame_info.outputSamps,
                starting_unread_bytes - unread_bytes);
        } else {
            if (pInstance->eof_reached) {
                ESP_LOGE(TAG, "status error %d, but EOF", mp3_dec_err);
                return DECODE_STATUS_DONE;
            } else if (mp3_dec_err == ERR_MP3_MAINDATA_UNDERFLOW) {
                // underflow indicates MP3Decode should be called again
                LOGI_1("underflow read ptr is 0x%p", read_ptr);
                return DECODE_STATUS_NO_DATA_CONTINUE;
            } else {
                // MP3Decode does not advance the input pointer when the frame
                // header is invalid. Leaving the pointer on the false sync makes
                // the next call fail on the same bytes forever, which floods the
                // log and freezes the player.
                if (read_ptr == frame_start &&
                    pInstance->read_ptr < pInstance->data_buf + pInstance->bytes_in_data_buf) {
                    pInstance->read_ptr++;
                }

                s_mp3_bad_frames++;
                int64_t now_us = esp_timer_get_time();
                if (now_us - s_mp3_last_error_log_us > 1000000) {
                    ESP_LOGW(TAG, "status error %d, skipped bad frame", mp3_dec_err);
                    s_mp3_last_error_log_us = now_us;
                }
                if (s_mp3_bad_frames > 256) {
                    ESP_LOGE(TAG, "too many bad MP3 frames, stopping track");
                    s_mp3_bad_frames = 0;
                    return DECODE_STATUS_DONE;
                }
                return DECODE_STATUS_NO_DATA_CONTINUE;
            }
        }
    } else {
        // if we are dropping data there were no frames decoded
        pData->frame_count = 0;

        // drop an even count of words
        size_t words_to_drop = unread_bytes / BYTES_IN_WORD;
        size_t bytes_to_drop = words_to_drop * BYTES_IN_WORD;

        // Keep the last byte when more file data may follow, because a sync word
        // can be split across two reads. Dropping the whole buffer used to lose it.
        if (!pInstance->eof_reached && unread_bytes > 1) {
            bytes_to_drop = unread_bytes - 1;
        } else if (unread_bytes < BYTES_IN_WORD) {
            bytes_to_drop = unread_bytes;
        }

        pInstance->read_ptr += bytes_to_drop;
        s_mp3_skipped += bytes_to_drop;

        int64_t now_us = esp_timer_get_time();
        if (now_us - s_mp3_last_error_log_us > 1000000) {
            ESP_LOGW(TAG, "MP3 sync word not found, skipped %u bytes", (unsigned)s_mp3_skipped);
            s_mp3_last_error_log_us = now_us;
        }

        size_t skip_limit = s_mp3_got_frame ? 32768 : 262144;
        if (pInstance->eof_reached || s_mp3_skipped > skip_limit || bytes_to_drop == 0) {
            ESP_LOGW(TAG, "MP3 stream lost, stopping track");
            return DECODE_STATUS_DONE;
        }
    }

    return DECODE_STATUS_CONTINUE;
}
