#pragma once
#include <QString>

// The quality slider is on the H.264 CQP scale (14..30). NVENC HEVC and AV1 reach the same picture quality at
// other CQP values (and OBS multiplies the AV1 CQP by 4 into AV1's 0..255 q-index), so their CQP is looked up here.
//
// Measured on an RTX 4060 Ti with 1080p60 gameplay (two 10 s Deadlock scenes), OBS's NVENC settings
// (CQP, preset p4, tune hq, AQ on, 2 B-frames): for every H.264 QP the HEVC/AV1 CQP with the same VMAF and the
// same PSNR was interpolated, and the mean of the two rounded down (towards better quality).
//  - AV1 needs a much lower CQP than H.264, and the gap grows with the QP; at the same quality it is 5-40% smaller.
//  - HEVC at QP-1 matches H.264 (VMAF -0.2, PSNR +0.7 dB) at about the same size.
namespace QualityMap {

inline constexpr int kMinQ = 14, kMaxQ = 30;

inline int nvencCqp(const QString &encoderId, int q)
{
	static constexpr int av1[kMaxQ - kMinQ + 1] = {7, 7, 8, 9, 10, 11, 13, 14, 16, 18, 21, 23, 25, 28, 30, 32, 33};
	if (q < kMinQ)
		q = kMinQ;
	if (q > kMaxQ)
		q = kMaxQ;
	if (encoderId.contains("av1"))
		return av1[q - kMinQ];
	if (encoderId.contains("hevc"))
		return q - 1;
	return q;
}

} // namespace QualityMap
