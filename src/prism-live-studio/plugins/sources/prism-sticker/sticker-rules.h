/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

inline constexpr char kPrismStickerSourceId[] = "prism_sticker_source";
inline constexpr char kLegacyPrismStickerSourceId[] = "prism_sticker_reaction";

inline bool mediaFileIdentityChanged(const QString &scannedFile, qint64 scannedMtime, qint64 scannedSize, const QString &currentFile, qint64 currentMtime,
				     qint64 currentSize)
{
	return scannedFile != currentFile || scannedMtime != currentMtime || scannedSize != currentSize;
}

inline float mediaScanRetryInterval(uint32_t failedScans)
{
	const uint32_t exponent = std::min(failedScans ? failedScans - 1 : 0U, 5U);
	return std::min(static_cast<float>(1U << exponent), 30.0f);
}
