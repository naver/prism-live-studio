/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

QString avErrorString(int error)
{
	char buffer[AV_ERROR_MAX_STRING_SIZE] = {};
	av_make_error_string(buffer, sizeof(buffer), error);
	return QString::fromUtf8(buffer);
}

static bool isScalerFreePixelFormat(AVPixelFormat fmt)
{
	switch (fmt) {
	case AV_PIX_FMT_YUYV422:
	case AV_PIX_FMT_YUV444P12LE:
	case AV_PIX_FMT_YUV444P:
	case AV_PIX_FMT_YUV422P:
	case AV_PIX_FMT_YUV422P10LE:
	case AV_PIX_FMT_UYVY422:
	case AV_PIX_FMT_YVYU422:
	case AV_PIX_FMT_NV12:
	case AV_PIX_FMT_YUV420P:
	case AV_PIX_FMT_YUV420P10LE:
	case AV_PIX_FMT_YUVA420P:
	case AV_PIX_FMT_YUVA422P:
	case AV_PIX_FMT_YUVA444P:
	case AV_PIX_FMT_YUVA444P12LE:
	case AV_PIX_FMT_P010LE:
	case AV_PIX_FMT_RGBA:
	case AV_PIX_FMT_BGRA:
	case AV_PIX_FMT_BGR0:
		return true;
	default:
		return false;
	}
}

static void updateScalerFreeState(int &firstFormat, bool &scalerFree, int frameFormat)
{
	if (firstFormat == AV_PIX_FMT_NONE) {
		firstFormat = frameFormat;
		scalerFree = isScalerFreePixelFormat(static_cast<AVPixelFormat>(firstFormat));
	} else if (frameFormat != firstFormat) {
		// mp_media builds its scaler once from the first decoded frame; a later
		// format change feeds the wrong planes into sws_scale.
		scalerFree = false;
	}
}

struct CompletedMediaScan {
	qint64 mtime;
	qint64 size;
	bool scalerFree;
};

static std::mutex completedMediaScansMutex;
static QCache<QString, CompletedMediaScan> completedMediaScans;
static void cacheCompletedMediaScan(const QFileInfo &file, bool scalerFree)
{
	if (!file.isFile()) {
		return;
	}

	std::lock_guard<std::mutex> lock(completedMediaScansMutex);
	const QString cacheKey = file.absoluteFilePath();
	completedMediaScans.insert(cacheKey, new CompletedMediaScan{file.lastModified().toMSecsSinceEpoch(), file.size(), scalerFree});
}

// Check every frame before allowing playback through the OBS media source.
static bool mediaStreamIsScalerFree(const QString &file, bool *scanComplete = nullptr, const std::atomic<uint64_t> *generation = nullptr, uint64_t expectedGeneration = 0)
{
	if (scanComplete) {
		*scanComplete = false;
	}

	struct Cancellation {
		const std::atomic<uint64_t> *generation;
		uint64_t expected;
		bool cancelled() const { return generation && generation->load() != expected; }
	} cancellation{generation, expectedGeneration};
	if (cancellation.cancelled())
		return false;
	const QFileInfo initialFile(file);
	const QString cacheKey = initialFile.absoluteFilePath();
	const qint64 initialMtime = initialFile.lastModified().toMSecsSinceEpoch();
	const qint64 initialSize = initialFile.size();
	if (initialFile.isFile()) {
		std::lock_guard<std::mutex> lock(completedMediaScansMutex);
		const auto *cached = completedMediaScans.object(cacheKey);
		if (cached && cached->mtime == initialMtime && cached->size == initialSize) {
			if (scanComplete)
				*scanComplete = true;
			return cached->scalerFree;
		}
	}
	bool completed = false;

	AVFormatContext *context = avformat_alloc_context();
	if (!context || cancellation.cancelled()) {
		avformat_free_context(context);
		return false;
	}
	context->interrupt_callback.callback = [](void *data) { return static_cast<Cancellation *>(data)->cancelled() ? 1 : 0; };
	context->interrupt_callback.opaque = &cancellation;
	const QByteArray path = file.toUtf8();
	AVDictionary *options = nullptr;
	av_dict_set(&options, "protocol_whitelist", "file", 0);
	const int openResult = avformat_open_input(&context, path.constData(), nullptr, &options);
	av_dict_free(&options);
	if (openResult < 0) {
		return false;
	}

	bool scalerFree = false;
	if (avformat_find_stream_info(context, nullptr) >= 0) {
		const int streamIndex = av_find_best_stream(context, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
		if (streamIndex >= 0) {
			const AVCodec *decoderCodec = avcodec_find_decoder(context->streams[streamIndex]->codecpar->codec_id);
			AVCodecContext *decoder = decoderCodec ? avcodec_alloc_context3(decoderCodec) : nullptr;
			AVFrame *frame = decoder ? av_frame_alloc() : nullptr;
			AVPacket *packet = decoder ? av_packet_alloc() : nullptr;
			bool setupOk = decoder && frame && packet;
			if (setupOk) {
				setupOk = avcodec_parameters_to_context(decoder, context->streams[streamIndex]->codecpar) >= 0;
			}
			if (setupOk) {
				setupOk = avcodec_open2(decoder, decoderCodec, nullptr) >= 0;
			}
			if (setupOk) {
				int firstFormat = AV_PIX_FMT_NONE;
				int decodedFrames = 0;
				bool scanFailed = false;
				scalerFree = true;
				int readRet = 0;
				while (!scanFailed && !cancellation.cancelled() && (readRet = av_read_frame(context, packet)) >= 0) {
					if (packet->stream_index != streamIndex) {
						av_packet_unref(packet);
						continue;
					}
					const int sendRet = avcodec_send_packet(decoder, packet);
					if (sendRet < 0) {
						blog(LOG_WARNING, "[prism-sticker] media scan failed: send packet error=%s file=%s", qUtf8Printable(avErrorString(sendRet)), qUtf8Printable(file));
						av_packet_unref(packet);
						scalerFree = false;
						scanFailed = true;
						break;
					}
					av_packet_unref(packet);
					int receiveRet = 0;
					while (!cancellation.cancelled() && (receiveRet = avcodec_receive_frame(decoder, frame)) >= 0) {
						++decodedFrames;
						updateScalerFreeState(firstFormat, scalerFree, frame->format);
					}
					if (!cancellation.cancelled() && receiveRet != AVERROR(EAGAIN) && receiveRet != AVERROR_EOF) {
						blog(LOG_WARNING, "[prism-sticker] media scan failed: receive frame error=%s file=%s", qUtf8Printable(avErrorString(receiveRet)), qUtf8Printable(file));
						scalerFree = false;
						scanFailed = true;
					}
				}
				scanFailed = scanFailed || cancellation.cancelled();
				if (!cancellation.cancelled() && readRet < 0 && readRet != AVERROR_EOF) {
					blog(LOG_WARNING, "[prism-sticker] media scan failed: read frame error=%s file=%s", qUtf8Printable(avErrorString(readRet)), qUtf8Printable(file));
					scalerFree = false;
					scanFailed = true;
				}
				if (!scanFailed) {
					const int flushRet = avcodec_send_packet(decoder, nullptr);
					if (flushRet >= 0) {
						int receiveRet = 0;
						while (!cancellation.cancelled() && (receiveRet = avcodec_receive_frame(decoder, frame)) >= 0) {
							++decodedFrames;
							updateScalerFreeState(firstFormat, scalerFree, frame->format);
						}
						if (!cancellation.cancelled() && receiveRet != AVERROR(EAGAIN) && receiveRet != AVERROR_EOF) {
							blog(LOG_WARNING, "[prism-sticker] media scan failed: drain receive error=%s file=%s", qUtf8Printable(avErrorString(receiveRet)), qUtf8Printable(file));
							scalerFree = false;
							scanFailed = true;
						}
					} else {
						blog(LOG_WARNING, "[prism-sticker] media scan failed: drain send error=%s file=%s", qUtf8Printable(avErrorString(flushRet)), qUtf8Printable(file));
						scalerFree = false;
						scanFailed = true;
					}
				}
				scanFailed = scanFailed || cancellation.cancelled();
				completed = !scanFailed;
				scalerFree = !scanFailed && scalerFree && decodedFrames > 0;
				av_packet_free(&packet);
				av_frame_free(&frame);
				avcodec_free_context(&decoder);
			} else {
				blog(LOG_WARNING, "[prism-sticker] media scan setup failed: file=%s", qUtf8Printable(file));
				av_frame_free(&frame);
				av_packet_free(&packet);
				avcodec_free_context(&decoder);
			}
		}
	}
	avformat_close_input(&context);
	if (scanComplete)
		*scanComplete = completed;
	if (completed && initialFile.isFile()) {
		const QFileInfo currentFile(file);
		if (currentFile.absoluteFilePath() == cacheKey && currentFile.lastModified().toMSecsSinceEpoch() == initialMtime && currentFile.size() == initialSize) {
			cacheCompletedMediaScan(currentFile, scalerFree);
		}
	}
	return scalerFree;
}
