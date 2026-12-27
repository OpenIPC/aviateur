#include "video_player.h"

#include <libavutil/frame.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <sstream>

#include "../../gui_interface.h"
#include "jpeg_encoder.h"

#ifdef _WIN32
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#include <miniaudio.h>

#define DEFAULT_GIF_FRAMERATE 10

VideoPlayerFfmpeg::VideoPlayerFfmpeg(const std::shared_ptr<Pathfinder::Device> &device,
                                     const std::shared_ptr<Pathfinder::Queue> &queue)
    : VideoPlayer(device, queue) {}

void VideoPlayerFfmpeg::update(float dt) {
    if (should_stop_playing_) {
        return;
    }

    if (video_info_changed_) {
        yuvRenderer_->updateTextureInfo(video_width_, video_height_, video_format_);
        video_info_changed_ = false;
    }

    std::shared_ptr<AVFrame> frame = getFrame();
    if (!frame) {
        return;
    }

#ifdef __APPLE__
    // Check if this is a hardware frame (VideoToolbox decoded, CVPixelBuffer in data[3])
    if (frame->data[3] && yuvRenderer_->isZeroCopyAvailable()) {
        yuvRenderer_->updateTextureFromHwFrame(frame);
        // If zero-copy failed (e.g., unsupported format), fall back to CPU transfer
        if (!yuvRenderer_->isTextureAllocated()) {
            static bool loggedOnce = false;
            if (!loggedOnce) {
                GuiInterface::Instance().PutLog(LogLevel::Warn, "Zero-copy failed, using CPU fallback");
                loggedOnce = true;
            }
            auto cpuFrame = std::shared_ptr<AVFrame>(av_frame_alloc(), [](AVFrame *f) { av_frame_free(&f); });
            if (av_hwframe_transfer_data(cpuFrame.get(), frame.get(), 0) == 0) {
                av_frame_copy_props(cpuFrame.get(), frame.get());
                if (cpuFrame->linesize[0]) {
                    yuvRenderer_->updateTextureData(cpuFrame);
                }
            }
        }
    } else {
        // Log once when using CPU path
        static bool loggedCpuPath = false;
        if (!loggedCpuPath && frame->linesize[0]) {
            if (!yuvRenderer_->isZeroCopyAvailable()) {
                GuiInterface::Instance().PutLog(LogLevel::Info,
                                                "Using CPU texture upload path (zero-copy not available)");
            } else if (!frame->data[3]) {
                GuiInterface::Instance().PutLog(LogLevel::Info,
                                                "Using CPU texture upload path (no CVPixelBuffer in frame)");
            }
            loggedCpuPath = true;
        }
        if (frame->linesize[0]) {
            yuvRenderer_->updateTextureData(frame);
        }
    }
#else
    {
        if (frame->linesize[0]) {
            yuvRenderer_->updateTextureData(frame);
        }
    }
#endif
}

void VideoPlayerFfmpeg::render(std::shared_ptr<Pathfinder::Texture> target) {
    yuvRenderer_->render(target);
}

std::shared_ptr<AVFrame> VideoPlayerFfmpeg::getFrame() {
    std::lock_guard lck(mtx);

    // No frame in the queue
    if (videoFrameQueue.empty()) {
        return nullptr;
    }

    // Get a frame from the queue
    std::shared_ptr<AVFrame> frame = videoFrameQueue.front();

    // Remove the frame from the queue.
    videoFrameQueue.pop();

    lastFrame_ = frame;

    return frame;
}

void VideoPlayerFfmpeg::play(const std::string &playUrl, bool forceSoftwareDecoding) {
    stop(); // Ensure previous threads are joined and resources released

    should_stop_playing_ = false;
    has_emitted_ready_ = false;
    url = playUrl;

    decoder = std::make_shared<FfmpegDecoder>();

#ifdef __APPLE__
    // Enable zero-copy path on decoder if the renderer supports it
    // (Metal backend on macOS with VideoToolbox hardware decoding)
    if (yuvRenderer_->isZeroCopyAvailable()) {
        decoder->SetZeroCopyEnabled(true);
        GuiInterface::Instance().PutLog(LogLevel::Info, "Zero-copy decoder path enabled", __FUNCTION__);
    }
#endif

    analysisThread = std::thread([this, forceSoftwareDecoding, localDecoder = decoder] {
        bool ok = localDecoder->OpenInput(url, forceSoftwareDecoding);
        if (!ok) {
            GuiInterface::Instance().PutLog(LogLevel::Error, "Loading URL failed: {}", url);
            GuiInterface::Instance().ShowTip("failed to connect", true);
            GuiInterface::Instance().EmitUrlStreamShouldStop();
            return;
        }

        current_decoder_name = localDecoder->hwDecoderName.value_or("Software");

        if (!isMuted && localDecoder->HasAudio()) {
            enableAudio();
        }

        // Bitrate callback.
        localDecoder->bitrateUpdateCallback = [](uint64_t bitrate) {
            GuiInterface::Instance().EmitBitrateUpdate(bitrate);
        };

        // Handle dynamic resolution change
        // Weak pointer: the decoder owns this callback, a shared_ptr would form a reference cycle.
        localDecoder->videoConfigChangedCallback =
            [this, weakDecoder = std::weak_ptr(localDecoder)](int w, int h, AVPixelFormat fmt) {
                const auto dec = weakDecoder.lock();
                if (dec && w > 0 && h > 0) {
                    // Auto-segment MP4 recording if resolution changes mid-recording
                    if (mp4Encoder_ && (w != video_width() || h != video_height())) {
                        handleRecordingSegmentChange();
                    }

                    // The decoder may have fallen back to software decoding.
                    const std::string previous_decoder_name = current_decoder_name;
                    current_decoder_name = dec->hwDecoderName.value_or("Software");
                    // If resolution or decoder changed, re-emit ready signal to update UI labels
                    if (!has_emitted_ready_ || w != video_width() || h != video_height() ||
                        current_decoder_name != previous_decoder_name) {
                        GuiInterface::Instance().EmitDecoderReady(w, h, dec->GetFramerate(), current_decoder_name);
                        has_emitted_ready_ = true;
                    }
                    update_video_info(w, h, fmt);
                }
            };

        decodeThread = std::thread([this, forceSoftwareDecoding, localDecoder] {
            int readRetryCount = 0;
            int sendPacketErrorCount = 0;
            int consecutiveFrameCount = 0;
            bool isSignalLostNotified = false;
            bool hasReopenedForSignalLoss = false;

            while (!should_stop_playing_) {
                try {
                    // Getting frame.
                    auto frame = localDecoder->GetNextFrame();
                    if (!frame) {
                        consecutiveFrameCount = 0;
                        continue;
                    }

                    consecutiveFrameCount++;
                    hasReopenedForSignalLoss = false;

                    // Success path: notify recovery only if we previously lost signal AND we have stable frames
                    if (consecutiveFrameCount >= 5) {
                        if (isSignalLostNotified) {
                            GuiInterface::Instance().ShowTip("signal restored", false);
                            isSignalLostNotified = false;
                        }
                        readRetryCount = 0;
                        sendPacketErrorCount = 0;
                    }

                    // Sync video info and emit ready signal if not done yet
                    if (!has_emitted_ready_ && frame->width > 0 && frame->height > 0) {
                        GuiInterface::Instance().EmitDecoderReady(frame->width,
                                                                  frame->height,
                                                                  localDecoder->GetFramerate(),
                                                                  current_decoder_name);
                        update_video_info(frame->width, frame->height, localDecoder->GetVideoFrameFormat());
                        has_emitted_ready_ = true;
                    }

                    if (restartRecordingAfterReconnect) {
                        restartRecordingAfterReconnect = false;
                        if (start_mp4_recording()) {
                            GuiInterface::Instance().PutLog(LogLevel::Info,
                                                            "New MP4 recording segment started after reconnect");
                        } else {
                            GuiInterface::Instance().PutLog(
                                LogLevel::Error,
                                "Failed to start new MP4 recording segment after reconnect");
                        }
                    }

                    // Push frame to the buffer queue.
                    // Latest frame wins: discard stale frames to minimize latency.
                    {
                        std::lock_guard lck(mtx);

                        while (!videoFrameQueue.empty()) {
                            videoFrameQueue.pop();
                        }

                        videoFrameQueue.push(frame);
                    }
                }
                // Decoder error.
                catch (const SendPacketException &e) {
                    consecutiveFrameCount = 0;
                    GuiInterface::Instance().PutLog(LogLevel::Error, "Send packet failed: {}", e.what());

                    if (++sendPacketErrorCount <= 10) {
                        // Prefer soft recovery on transient RTP loss: flush broken decoder state
                        // and wait for the next keyframe without dropping the input or splitting MP4.
                        GuiInterface::Instance().PutLog(
                            LogLevel::Info,
                            "Flushing video decoder and waiting for next keyframe (attempt {}/10)",
                            sendPacketErrorCount);
                        localDecoder->FlushVideoDecoder();
                    } else {
                        // Fall back to a full reconnect only after repeated post-flush failures.
                        has_emitted_ready_ = false;
                        GuiInterface::Instance().ShowTip("codec error, reconnecting...", true);
                        isSignalLostNotified = true;

                        if (mp4Encoder_) {
                            GuiInterface::Instance().PutLog(
                                LogLevel::Info,
                                "Stopping current MP4 segment due to send packet error reconnect");
                            stop_mp4_recording();
                            restartRecordingAfterReconnect = true;
                        }

                        localDecoder->CloseInput();
                        std::this_thread::sleep_for(std::chrono::seconds(1));
                        if (localDecoder->OpenInput(url, forceSoftwareDecoding)) {
                            sendPacketErrorCount = 0;
                            readRetryCount = 0;
                        }
                    }
                }
                // Read frame error, mostly due to a lost signal.
                catch (const ReadFrameException &e) {
                    consecutiveFrameCount = 0;
                    has_emitted_ready_ = false;
                    localDecoder->ResetTimeout();

                    if (!isSignalLostNotified) {
                        GuiInterface::Instance().PutLog(LogLevel::Error, "Read frame failed: {}", e.what());
                        GuiInterface::Instance().ShowTip("no signal", true);
                        isSignalLostNotified = true;
                    }

                    // Re-open input once after signal loss to reset FFmpeg RTP state (SSRC, sequence numbers, etc.),
                    // then keep the input open and wait passively without tearing down the decoder repeatedly.
                    if (!hasReopenedForSignalLoss) {
                        readRetryCount++;
                        if (readRetryCount >= 1) {
                            if (mp4Encoder_) {
                                GuiInterface::Instance().PutLog(
                                    LogLevel::Info,
                                    "Stopping current MP4 segment due to signal loss reconnect");
                                stop_mp4_recording();
                                restartRecordingAfterReconnect = true;
                            }

                            localDecoder->CloseInput();
                            if (localDecoder->OpenInput(url, forceSoftwareDecoding)) {
                                GuiInterface::Instance().PutLog(LogLevel::Info,
                                                                "Input reopened successfully, waiting for data...");
                                sendPacketErrorCount = 0;
                                readRetryCount = 0;
                                hasReopenedForSignalLoss = true;
                            } else {
                                std::this_thread::sleep_for(std::chrono::seconds(1));
                            }
                        }
                    }
                }
                // Break on other unknown errors.
                catch (const std::exception &e) {
                    GuiInterface::Instance().PutLog(LogLevel::Error, "Unknown error in decode thread: {}", e.what());
                    break;
                }
            }
        });
    });
}

void VideoPlayerFfmpeg::stop() {
    should_stop_playing_ = true;

    // Explicitly stop active recordings on player stop
    stop_mp4_recording();
    stop_gif_recording();

    if (decoder) {
        decoder->abortRequest = true;
    }

    if (analysisThread.joinable()) {
        if (analysisThread.get_id() == std::this_thread::get_id()) {
            analysisThread.detach();
        } else {
            analysisThread.join();
        }
    }
    if (decodeThread.joinable()) {
        if (decodeThread.get_id() == std::this_thread::get_id()) {
            decodeThread.detach();
        } else {
            decodeThread.join();
        }
    }

    {
        std::lock_guard lck(mtx);
        videoFrameQueue = std::queue<std::shared_ptr<AVFrame>>();
    }

    // Do this before closing input.
    disableAudio();

    if (decoder) {
        decoder->CloseInput();
        decoder.reset();
    }

    update_video_info(0, 0, AV_PIX_FMT_NONE);
}

void VideoPlayerFfmpeg::set_muted(bool muted) {
    isMuted = muted;

    if (!decoder || !decoder->HasAudio()) {
        return;
    }

    if (!muted) {
        decoder->ClearAudioBuff();

        if (!enableAudio()) {
            return;
        }
    } else {
        disableAudio();
    }
}

VideoPlayerFfmpeg::~VideoPlayerFfmpeg() {
    stop();
}

std::string VideoPlayerFfmpeg::capture_jpeg() {
    if (!lastFrame_) {
        return "";
    }

    auto dir = GuiInterface::GetCaptureDir();

    try {
        if (!std::filesystem::exists(dir)) {
            std::filesystem::create_directories(dir);
        }
    } catch (const std::exception &e) {
        std::cerr << e.what() << std::endl;
    }

    std::stringstream filePath;
    filePath << dir;
    filePath << std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch())
                    .count()
             << ".jpg";

    std::ofstream outfile(filePath.str());
    outfile.close();

    // If the frame is a hardware frame (zero-copy path), convert to CPU for encoding
    std::shared_ptr<AVFrame> frameForEncode = lastFrame_;
#ifdef __APPLE__
    if (lastFrame_->data[3]) {
        auto cpuFrame = std::shared_ptr<AVFrame>(av_frame_alloc(), [](AVFrame *f) { av_frame_free(&f); });
        if (av_hwframe_transfer_data(cpuFrame.get(), lastFrame_.get(), 0) < 0) {
            GuiInterface::Instance().PutLog(LogLevel::Warn, "av_hwframe_transfer_data failed for JPEG capture");
            return "";
        }
        av_frame_copy_props(cpuFrame.get(), lastFrame_.get());
        frameForEncode = cpuFrame;
    }
#endif

    auto ok = JpegEncoder::encodeJpeg(filePath.str(), frameForEncode);

    return ok ? std::string(filePath.str()) : "";
}

bool VideoPlayerFfmpeg::can_record() const {
    if (should_stop_playing_ || !decoder || !decoder->HasVideo()) {
        return false;
    }
    if (decoder->GetWidth() <= 0 || decoder->GetHeight() <= 0) {
        return false;
    }
    if (!decoder->pFormatCtx || decoder->videoStreamIndex < 0 ||
        decoder->videoStreamIndex >= static_cast<int>(decoder->pFormatCtx->nb_streams)) {
        return false;
    }
    const AVStream *stream = decoder->pFormatCtx->streams[decoder->videoStreamIndex];
    if (!stream || !stream->codecpar || stream->time_base.num <= 0 || stream->time_base.den <= 0) {
        return false;
    }
    return true;
}

bool VideoPlayerFfmpeg::start_mp4_recording() {
    if (should_stop_playing_ || !decoder || !decoder->HasVideo()) {
        return false;
    }

    if (decoder->GetWidth() <= 0 || decoder->GetHeight() <= 0) {
        GuiInterface::Instance().PutLog(LogLevel::Warn, "Cannot start MP4 recording: video dimensions not ready yet");
        return false;
    }

    auto dir = GuiInterface::GetCaptureDir();

    try {
        if (!std::filesystem::exists(dir)) {
            std::filesystem::create_directories(dir);
        }
    } catch (const std::exception &e) {
        std::cerr << e.what() << std::endl;
    }

    std::stringstream filePath;
    filePath << dir;
    filePath << std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch())
                    .count()
             << ".mp4";

    std::ofstream outfile(filePath.str());
    outfile.close();

    auto encoder = std::make_shared<Mp4Encoder>(filePath.str());

    // Audio track.
    if (decoder->HasAudio()) {
        encoder->addTrack(decoder->pFormatCtx->streams[decoder->audioStreamIndex], decoder->pAudioCodecCtx);
    }

    // Add video track with codec context extradata (or cached in-band parameter sets) for MP4 compatibility.
    if (decoder->HasVideo()) {
        const AVStream *vstream = decoder->pFormatCtx->streams[decoder->videoStreamIndex];
        const auto cachedExtradata = decoder->GetVideoExtradata();
        GuiInterface::Instance().PutLog(
            LogLevel::Info,
            "Starting MP4 recording: {}x{}, stream extradata={}, ctx extradata={}, cached extradata={}, tb={}/{}",
            decoder->GetWidth(),
            decoder->GetHeight(),
            (vstream && vstream->codecpar) ? vstream->codecpar->extradata_size : -1,
            decoder->pVideoCodecCtx ? decoder->pVideoCodecCtx->extradata_size : -1,
            cachedExtradata.size(),
            vstream ? vstream->time_base.num : -1,
            vstream ? vstream->time_base.den : -1);
        encoder->addTrack(decoder->pFormatCtx->streams[decoder->videoStreamIndex],
                          decoder->pVideoCodecCtx,
                          cachedExtradata);
    }

    if (!encoder->start()) {
        GuiInterface::Instance().PutLog(LogLevel::Error, "Failed to initialize MP4 encoder");
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(mp4RecordingMtx_);
        mp4Encoder_ = encoder;
    }

    // Set NALU reception callback thread-safely with local encoder snapshot pattern
    decoder->SetGotPktCallback([this](const std::shared_ptr<AVPacket> &packet) {
        if (!packet || !decoder) {
            return;
        }
        std::shared_ptr<Mp4Encoder> enc;
        {
            std::lock_guard<std::mutex> lock(mp4RecordingMtx_);
            enc = mp4Encoder_;
        }
        if (enc) {
            const bool isVideo = packet->stream_index == decoder->videoStreamIndex;
            if (isVideo && !enc->isHeaderWritten()) {
                enc->writePacket(packet, true, decoder->GetVideoExtradata());
            } else {
                enc->writePacket(packet, isVideo);
            }
        }
    });

    return true;
}

std::string VideoPlayerFfmpeg::stop_mp4_recording() const {
    if (decoder) {
        decoder->SetGotPktCallback(nullptr);
    }

    std::shared_ptr<Mp4Encoder> encoder;
    {
        std::lock_guard<std::mutex> lock(mp4RecordingMtx_);
        encoder = mp4Encoder_;
        mp4Encoder_.reset();
    }

    if (!encoder) {
        return {};
    }

    encoder->stop();
    return encoder->saveFilePath_;
}

bool VideoPlayerFfmpeg::start_gif_recording() {
    if (should_stop_playing_) {
        return false;
    }

    if (!(decoder && decoder->HasVideo())) {
        return false;
    }

    std::stringstream gif_file_path;
    gif_file_path << "recording/";
    gif_file_path << std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::system_clock::now().time_since_epoch())
                         .count()
                  << ".gif";

    gifEncoder_ = std::make_shared<GifEncoder>();

    if (!gifEncoder_->open(decoder->width,
                           decoder->height,
                           decoder->GetVideoFrameFormat(),
                           DEFAULT_GIF_FRAMERATE,
                           gif_file_path.str())) {
        return false;
    }

    // Set decoded frame callback thread-safely
    decoder->SetGotVideoFrameCallback([this](const std::shared_ptr<AVFrame> &frame) {
        if (!gifEncoder_) {
            return;
        }
        if (!gifEncoder_->isOpened()) {
            return;
        }
        // Skip frames according to GIF framerate
        uint64_t now =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        if (gifEncoder_->getLastEncodeTime() + 1000 / gifEncoder_->getFrameRate() > now) {
            return;
        }

        // If the frame is a hardware frame (zero-copy), convert to CPU for GIF encoding
        std::shared_ptr<AVFrame> frameForEncode = frame;
#ifdef __APPLE__
        if (frame->data[3]) {
            auto cpuFrame = std::shared_ptr<AVFrame>(av_frame_alloc(), [](AVFrame *f) { av_frame_free(&f); });
            if (av_hwframe_transfer_data(cpuFrame.get(), frame.get(), 0) < 0) {
                return;
            }
            av_frame_copy_props(cpuFrame.get(), frame.get());
            frameForEncode = cpuFrame;
        }
#endif

        gifEncoder_->encodeFrame(frameForEncode);
    });

    return true;
}

std::string VideoPlayerFfmpeg::stop_gif_recording() const {
    if (decoder) {
        decoder->SetGotVideoFrameCallback(nullptr);
    }
    if (!gifEncoder_) {
        return "";
    }
    gifEncoder_->close();
    auto savePath = gifEncoder_->_saveFilePath;
    gifEncoder_.reset();
    return savePath;
}

std::shared_ptr<FfmpegDecoder> VideoPlayerFfmpeg::getDecoder() const {
    return decoder;
}

void audio_callback(ma_device *pDevice, void *pOutput, const void *pInput, ma_uint32 frameCount) {
    (void)pInput;
    auto *player = static_cast<VideoPlayerFfmpeg *>(pDevice->pUserData);
    if (!player || !player->getDecoder()) {
        return;
    }

    const ma_uint32 bytesPerFrame = ma_get_bytes_per_frame(pDevice->playback.format, pDevice->playback.channels);
    const size_t byteCount = static_cast<size_t>(frameCount) * bytesPerFrame;
    if (byteCount == 0) {
        return;
    }

    if (!player->getDecoder()->ReadAudioBuff(static_cast<uint8_t *>(pOutput), byteCount)) {
        std::memset(pOutput, 0, byteCount);
    }
}

bool VideoPlayerFfmpeg::enableAudio() {
    if (!decoder) {
        return false;
    }
    if (!decoder->HasAudio()) {
        return false;
    }
    if (audioDevice_) {
        GuiInterface::Instance().PutLog(LogLevel::Warn, "Audio device already exists!");
        return false;
    }

    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_s16;
    config.playback.channels = static_cast<ma_uint32>(decoder->GetAudioChannelCount());
    config.sampleRate = static_cast<ma_uint32>(decoder->GetAudioSampleRate());
    config.dataCallback = audio_callback;
    config.pUserData = this;

    auto *device = new ma_device{};
    if (ma_device_init(nullptr, &config, device) != MA_SUCCESS) {
        delete device;
        GuiInterface::Instance().PutLog(LogLevel::Warn, "Miniaudio init audio device failed!");
        return false;
    }

    if (ma_device_start(device) != MA_SUCCESS) {
        ma_device_uninit(device);
        delete device;
        GuiInterface::Instance().PutLog(LogLevel::Warn, "Miniaudio start audio device failed!");
        return false;
    }

    audioDevice_ = device;
    return true;
}

void VideoPlayerFfmpeg::disableAudio() {
    if (audioDevice_) {
        ma_device_uninit(audioDevice_);
        delete audioDevice_;
        audioDevice_ = nullptr;
    }
}

bool VideoPlayerFfmpeg::hasAudio() const {
    if (!decoder) {
        return false;
    }

    return decoder->HasAudio();
}

void VideoPlayerFfmpeg::handleRecordingSegmentChange() {
    std::shared_ptr<Mp4Encoder> enc;
    {
        std::lock_guard<std::mutex> lock(mp4RecordingMtx_);
        enc = mp4Encoder_;
    }
    if (!enc) {
        return;
    }

    GuiInterface::Instance().PutLog(LogLevel::Info,
                                    "Auto-segmenting MP4 recording due to stream reconnect or resolution change");

    std::string savedFile = stop_mp4_recording();
    if (!savedFile.empty()) {
        GuiInterface::Instance().PutLog(LogLevel::Info, "Previous MP4 segment saved: {}", savedFile);
        GuiInterface::Instance().ShowTip("recording segment saved", false);
    }

    if (start_mp4_recording()) {
        GuiInterface::Instance().PutLog(LogLevel::Info, "New MP4 recording segment started automatically");
    } else {
        GuiInterface::Instance().PutLog(LogLevel::Error, "Failed to start new MP4 recording segment");
    }
}
