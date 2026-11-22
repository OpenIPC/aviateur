#pragma once

#include <optional>
#include <vector>

/// Link statistics shown in the HUD. Implemented by every video link.
class VideoLink {
public:
    virtual ~VideoLink() = default;

    /// Packets lost in the last 1 s window.
    virtual int get_packet_loss() const = 0;

    /// One 0-100 score per signal bar. Empty when the link has no signal data.
    virtual std::vector<int> get_link_score() const = 0;

    /// Interarrival jitter, if the link measures it.
    virtual std::optional<double> get_jitter_ms() const = 0;
};
