#pragma once
#include <cmath>
#include <string_view>

namespace esp_icon_cache
{
struct SnapshotSpec
{
    int width=0,height=0,format=0;

    int flags=4|2048|4096;
    bool valid() const { return width>0 && height>0 && format>0; }
};

inline SnapshotSpec snapshotSpec(int width,int height,int format,int activeMipLimit)
{
    if (width<=0 || height<=0 || format<=0 || activeMipLimit<0 || activeMipLimit>30) return {};
    return {width>>activeMipLimit ? width>>activeMipLimit : 1,
        height>>activeMipLimit ? height>>activeMipLimit : 1,format};
}

inline bool imageApplied(bool loading,std::wstring_view requestedId,std::wstring_view currentId,
                         std::wstring_view requestedPath,std::wstring_view appliedPath)
{
    return !loading && !requestedId.empty() && requestedId==currentId &&
        !requestedPath.empty() && requestedPath==appliedPath;
}

inline bool validUv(float x,float y,float width,float height)
{
    return std::isfinite(x) && std::isfinite(y) && std::isfinite(width) && std::isfinite(height) &&
        width!=0 && height!=0 && x>=0 && x<=1 && y>=0 && y<=1 &&
        x+width>=0 && x+width<=1 && y+height>=0 && y+height<=1;
}
}
