#pragma once

#include <string>
#include <string_view>

namespace CloudinaryService
{
enum class UploadError
{
    None,
    NotConfigured,
    Failed
};

struct UploadResult
{
    UploadError error = UploadError::Failed;
    std::string imageUrl;
    std::string publicId;
};

std::string detectImageMimeType(std::string_view imageBytes);
UploadResult uploadImage(std::string_view imageBytes,
                         const std::string &mimeType,
                         const std::string &purpose);
}  // namespace CloudinaryService