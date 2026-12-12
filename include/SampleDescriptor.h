/*
 * SampleDescriptor.h - a 24 number fingerprint of a short sound
 *                     and the distance between two of them
 *
 * Copyright (c) 2026 DhunZilla contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#ifndef LMMS_SAMPLE_DESCRIPTOR_H
#define LMMS_SAMPLE_DESCRIPTOR_H

#include <array>
#include <cstddef>
#include <optional>

#include "LmmsTypes.h"
#include "SampleFrame.h"
#include "lmms_export.h"

namespace lmms {

//! Number of values of a sample descriptor.
constexpr std::size_t SampleDescriptorSize = 24;

//! 24 numbers describing how a short sound sounds: log band shares, spectral
//! centroid, flatness, rolloff and flux, envelope shape, zero crossings, ...
using SampleDescriptor = std::array<double, SampleDescriptorSize>;

//! Fingerprints the first 10 seconds (at the buffer's own rate) of a stereo buffer; empty for null input, a
//! rate below 22000, silence and a signal without band energy. Non-finite samples count as 0.0.
LMMS_EXPORT auto sampleDescriptor(const SampleFrame* buffer, f_cnt_t frames, int sampleRate)
	-> std::optional<SampleDescriptor>;

//! The scaled euclidean distance of two descriptors: 0 for equal ones.
LMMS_EXPORT auto descriptorDistance(const SampleDescriptor& a, const SampleDescriptor& b) -> double;

} // namespace lmms

#endif // LMMS_SAMPLE_DESCRIPTOR_H
