#include "orosmo/renderer/bind_group_cache.hpp"

#include <algorithm>

namespace orosmo::renderer
{

BindGroupCache::~BindGroupCache() { clear(); }

core::Result<rhi::BindGroupHandle> BindGroupCache::get(rhi::Device &device, const rhi::BindGroupDesc &desc)
{
    for (Kept &kept : groups_)
    {
        if (kept.entries == desc.entries)
        {
            kept.lastFrame = frame_;
            return kept.group;
        }
    }
    auto group = device.createBindGroup(desc);
    if (!group)
    {
        return std::unexpected(group.error());
    }
    device_ = &device;
    groups_.push_back({.entries = desc.entries, .group = *group, .lastFrame = frame_});
    return *group;
}

void BindGroupCache::frameEnded() noexcept
{
    std::erase_if(groups_,
                  [this](const Kept &kept)
                  {
                      if (frame_ - kept.lastFrame < kKeepFrames)
                      {
                          return false;
                      }
                      device_->destroy(kept.group);
                      return true;
                  });
    ++frame_;
}

void BindGroupCache::clear() noexcept
{
    for (const Kept &kept : groups_)
    {
        device_->destroy(kept.group);
    }
    groups_.clear();
}

} // namespace orosmo::renderer
