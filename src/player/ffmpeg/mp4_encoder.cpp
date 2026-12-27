#include "mp4_encoder.h"

#include "src/gui_interface.h"

Mp4Encoder::Mp4Encoder(const std::string &saveFilePath) {
    AVFormatContext *ctx = nullptr;

    int ret = avformat_alloc_output_context2(&ctx, nullptr, "mp4", saveFilePath.c_str());

    if (ret < 0 || !ctx) {
        GuiInterface::Instance().PutLog(LogLevel::Error, "Failed to create MP4 output context");
        return;
    }

    formatCtx_ = std::shared_ptr<AVFormatContext>(ctx, &avformat_free_context);

    saveFilePath_ = saveFilePath;
}

Mp4Encoder::~Mp4Encoder() {
    if (isOpen_) {
        stop();
    }
}

bool Mp4Encoder::copyExtradataToStreamLocked(AVStream *os, const uint8_t *data, int size) {
    if (!os || !os->codecpar || !data || size <= 0) {
        return false;
    }
    uint8_t *buf = static_cast<uint8_t *>(av_mallocz(static_cast<size_t>(size) + AV_INPUT_BUFFER_PADDING_SIZE));
    if (!buf) {
        return false;
    }
    memcpy(buf, data, static_cast<size_t>(size));
    if (os->codecpar->extradata) {
        av_freep(&os->codecpar->extradata);
    }
    os->codecpar->extradata = buf;
    os->codecpar->extradata_size = size;
    return true;
}

bool Mp4Encoder::writeHeaderLocked() {
    if (!formatCtx_ || !formatCtx_->pb) {
        return false;
    }

    // Write output stream header information
    AVDictionary *opts = nullptr;
    // Fragmented MP4 flags for maximum resilience against crashes + QuickTime compatibility (write_colr)
    av_dict_set(&opts, "movflags", "frag_keyframe+empty_moov+default_base_moof+write_colr", 0);
    const int ret = avformat_write_header(formatCtx_.get(), &opts);
    av_dict_free(&opts);

    if (ret < 0) {
        char errbuf[AV_ERROR_MAX_STRING_SIZE] = {};
        av_strerror(ret, errbuf, sizeof(errbuf));
        GuiInterface::Instance().PutLog(LogLevel::Error, "avformat_write_header failed: {}", errbuf);
        return false;
    }

    headerWritten_.store(true);
    return true;
}

void Mp4Encoder::addTrack(AVStream *stream,
                          const AVCodecContext *codecCtx,
                          const std::vector<uint8_t> &fallbackExtradata) {
    if (!formatCtx_ || !stream || !stream->codecpar) {
        return;
    }

    if (stream->time_base.num <= 0 || stream->time_base.den <= 0) {
        GuiInterface::Instance().PutLog(LogLevel::Warn, "Mp4Encoder::addTrack failed: invalid time_base");
        return;
    }

    std::lock_guard lock(writeMtx_);

    if (isOpen_) {
        return;
    }

    // Prevent duplicate tracks
    if (stream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO && audioIndex >= 0) {
        return;
    }
    if (stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && videoIndex >= 0) {
        return;
    }

    AVStream *os = avformat_new_stream(formatCtx_.get(), nullptr);
    if (!os) {
        return;
    }
    int ret = avcodec_parameters_copy(os->codecpar, stream->codecpar);
    if (ret < 0) {
        GuiInterface::Instance().PutLog(LogLevel::Error, "avcodec_parameters_copy failed: {}", ret);
        return;
    }

    // Copy extradata from codec context or cached in-band parameter sets if missing from stream codecpar
    // (required for valid hvcC/avcC boxes in MP4 headers).
    if (os->codecpar->extradata_size == 0) {
        if (codecCtx && codecCtx->extradata && codecCtx->extradata_size > 0) {
            copyExtradataToStreamLocked(os, codecCtx->extradata, codecCtx->extradata_size);
        } else if (!fallbackExtradata.empty()) {
            copyExtradataToStreamLocked(os, fallbackExtradata.data(), static_cast<int>(fallbackExtradata.size()));
        }
    }

    if (stream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
        audioIndex = os->index;
        originAudioTimeBase_ = stream->time_base;
        os->codecpar->codec_tag = 0;
    } else if (stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
        videoIndex = os->index;
        originVideoTimeBase_ = stream->time_base;

        // Ensure video dimensions are populated (RTP stream codecpar often starts with width/height == 0)
        if (os->codecpar->width <= 0 || os->codecpar->height <= 0) {
            if (codecCtx && codecCtx->width > 0 && codecCtx->height > 0) {
                os->codecpar->width = codecCtx->width;
                os->codecpar->height = codecCtx->height;
            }
        }

        // macOS QuickTime Player strictly requires 'hvc1' fourcc tag for HEVC streams (instead of 'hev1')
        if (stream->codecpar->codec_id == AV_CODEC_ID_HEVC) {
            os->codecpar->codec_tag = MKTAG('h', 'v', 'c', '1');
        } else {
            os->codecpar->codec_tag = 0;
        }
    }
}

bool Mp4Encoder::start() {
    std::lock_guard lock(writeMtx_);

    if (isOpen_ || startedOnce_ || !formatCtx_ || !formatCtx_->oformat) {
        GuiInterface::Instance().PutLog(LogLevel::Error, "Mp4Encoder::start failed: invalid state or context");
        return false;
    }

    // A video track is required. Audio track is optional.
    if (videoIndex < 0) {
        GuiInterface::Instance().PutLog(LogLevel::Error, "Mp4Encoder::start failed: missing video track");
        return false;
    }

    if (const int err = avio_open(&formatCtx_->pb, saveFilePath_.c_str(), AVIO_FLAG_WRITE); err < 0) {
        char errbuf[AV_ERROR_MAX_STRING_SIZE] = {};
        av_strerror(err, errbuf, sizeof(errbuf));
        GuiInterface::Instance().PutLog(LogLevel::Error, "avio_open failed for {}: {}", saveFilePath_, errbuf);
        return false;
    }

    const AVStream *videoStream = formatCtx_->streams[videoIndex];
    const bool needsParamSetExtradata =
        videoStream && videoStream->codecpar &&
        (videoStream->codecpar->codec_id == AV_CODEC_ID_HEVC || videoStream->codecpar->codec_id == AV_CODEC_ID_H264);
    const bool hasExtradata = videoStream && videoStream->codecpar && videoStream->codecpar->extradata_size > 0;

    if (!needsParamSetExtradata || hasExtradata) {
        if (!writeHeaderLocked()) {
            if (formatCtx_->pb) {
                avio_closep(&formatCtx_->pb);
            }
            return false;
        }
    } else {
        headerWritten_.store(false);
        GuiInterface::Instance().PutLog(
            LogLevel::Info,
            "MP4 header write deferred until in-band parameter sets and keyframe are received");
    }

    isOpen_ = true;
    startedOnce_ = true;
    writtenKeyFrame_ = false;

    return true;
}

void Mp4Encoder::writePacket(const std::shared_ptr<AVPacket> &pkt,
                             bool isVideo,
                             const std::vector<uint8_t> &fallbackExtradata) {
    if (!pkt) {
        return;
    }

    std::lock_guard lock(writeMtx_);
    if (!isOpen_ || !formatCtx_) {
        return;
    }

    const int streamIndex = isVideo ? videoIndex : audioIndex;
    if (streamIndex < 0 || streamIndex >= static_cast<int>(formatCtx_->nb_streams)) {
        return;
    }

    if (!headerWritten_.load()) {
        if (!isVideo || !(pkt->flags & AV_PKT_FLAG_KEY) || fallbackExtradata.empty()) {
            return;
        }

        AVStream *videoStream = formatCtx_->streams[videoIndex];
        if (!copyExtradataToStreamLocked(videoStream,
                                         fallbackExtradata.data(),
                                         static_cast<int>(fallbackExtradata.size()))) {
            return;
        }

        GuiInterface::Instance().PutLog(LogLevel::Info,
                                        "Writing deferred MP4 header with {} bytes of cached extradata",
                                        fallbackExtradata.size());
        if (!writeHeaderLocked()) {
            return;
        }
    }

    // Wait for the first video keyframe before writing packets
    if (videoIndex >= 0 && !writtenKeyFrame_) {
        if (!isVideo || !(pkt->flags & AV_PKT_FLAG_KEY)) {
            return;
        }
    }

    // Clone packet to isolate metadata/timestamp changes from the live player thread
    AVPacket *clonedPkt = av_packet_clone(pkt.get());
    if (!clonedPkt) {
        return;
    }

    std::shared_ptr<AVPacket> newPkt(clonedPkt, [](AVPacket *p) { av_packet_free(&p); });

    const AVRational timeBase = isVideo ? originVideoTimeBase_ : originAudioTimeBase_;
    newPkt->stream_index = streamIndex;
    av_packet_rescale_ts(newPkt.get(), timeBase, formatCtx_->streams[streamIndex]->time_base);
    newPkt->pos = -1;

    // Capture keyframe state BEFORE calling av_interleaved_write_frame (which wipes newPkt properties on return)
    const bool isKeyFrame = isVideo && (newPkt->flags & AV_PKT_FLAG_KEY);

    int ret = av_interleaved_write_frame(formatCtx_.get(), newPkt.get());
    if (ret < 0) {
        char errStr[AV_ERROR_MAX_STRING_SIZE] = {};
        av_strerror(ret, errStr, sizeof(errStr));
        GuiInterface::Instance().PutLog(LogLevel::Error, "av_interleaved_write_frame failed: {}", errStr);
        return;
    }

    if (isKeyFrame) {
        writtenKeyFrame_ = true;
    }
}

void Mp4Encoder::stop() {
    std::lock_guard lock(writeMtx_);

    if (!isOpen_) {
        return;
    }
    isOpen_ = false;

    if (formatCtx_) {
        if (headerWritten_.load()) {
            int ret = av_write_trailer(formatCtx_.get());
            if (ret < 0) {
                char errbuf[AV_ERROR_MAX_STRING_SIZE] = {};
                av_strerror(ret, errbuf, sizeof(errbuf));
                GuiInterface::Instance().PutLog(LogLevel::Error, "av_write_trailer failed: {}", errbuf);
            }
        }
        if (formatCtx_->pb) {
            avio_closep(&formatCtx_->pb);
        }
    }
}
