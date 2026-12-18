#include "CloudinaryService.h"

#include <curl/curl.h>
#include <json/json.h>
#include <openssl/evp.h>
#include <sodium.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <memory>
#include <string>

namespace
{
constexpr size_t maxCloudinaryResponseBytes = 1024 * 1024;

size_t appendResponse(char *data, size_t size, size_t count, void *userData)
{
    const size_t byteCount = size * count;
    auto *response = static_cast<std::string *>(userData);
    if (byteCount > maxCloudinaryResponseBytes - response->size())
    {
        return 0;
    }
    response->append(data, byteCount);
    return byteCount;
}

bool addField(curl_mime *form, const char *name, const std::string &value)
{
    auto *part = curl_mime_addpart(form);
    return part != nullptr && curl_mime_name(part, name) == CURLE_OK &&
           curl_mime_data(part, value.c_str(), CURL_ZERO_TERMINATED) == CURLE_OK;
}

bool isValidCloudName(const std::string &cloudName)
{
    return !cloudName.empty() &&
           std::all_of(cloudName.begin(), cloudName.end(), [](unsigned char character) {
               return std::isalnum(character) || character == '-' || character == '_';
           });
}

std::string makeSignature(const std::string &folder,
                          const std::string &publicId,
                          const std::string &timestamp,
                          const std::string &apiSecret)
{
    const std::string signingText = "folder=" + folder + "&public_id=" + publicId +
                                    "&timestamp=" + timestamp + apiSecret;
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digestLength = 0;
    if (EVP_Digest(signingText.data(),
                   signingText.size(),
                   digest.data(),
                   &digestLength,
                   EVP_sha1(),
                   nullptr) != 1)
    {
        return {};
    }

    static constexpr char hexDigits[] = "0123456789abcdef";
    std::string signature;
    signature.reserve(digestLength * 2);
    for (unsigned int index = 0; index < digestLength; ++index)
    {
        signature.push_back(hexDigits[digest[index] >> 4]);
        signature.push_back(hexDigits[digest[index] & 0x0f]);
    }
    return signature;
}

std::string fileNameForMimeType(const std::string &mimeType)
{
    if (mimeType == "image/jpeg")
    {
        return "upload.jpg";
    }
    if (mimeType == "image/png")
    {
        return "upload.png";
    }
    if (mimeType == "image/gif")
    {
        return "upload.gif";
    }
    return "upload.webp";
}
}  // namespace

namespace CloudinaryService
{
std::string detectImageMimeType(std::string_view imageBytes)
{
    const auto *bytes = reinterpret_cast<const unsigned char *>(imageBytes.data());
    const auto length = imageBytes.size();

    if (length >= 8 && bytes[0] == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' &&
        bytes[3] == 'G' && bytes[4] == 0x0d && bytes[5] == 0x0a &&
        bytes[6] == 0x1a && bytes[7] == 0x0a)
    {
        return "image/png";
    }
    if (length >= 3 && bytes[0] == 0xff && bytes[1] == 0xd8 && bytes[2] == 0xff)
    {
        return "image/jpeg";
    }
    if (length >= 6 && (imageBytes.substr(0, 6) == "GIF87a" ||
                        imageBytes.substr(0, 6) == "GIF89a"))
    {
        return "image/gif";
    }
    if (length >= 12 && imageBytes.substr(0, 4) == "RIFF" &&
        imageBytes.substr(8, 4) == "WEBP")
    {
        return "image/webp";
    }
    return {};
}

UploadResult uploadImage(std::string_view imageBytes,
                         const std::string &mimeType,
                         const std::string &purpose)
{
    const char *cloudNameValue = std::getenv("CLOUDINARY_CLOUD_NAME");
    const char *apiKeyValue = std::getenv("CLOUDINARY_API_KEY");
    const char *apiSecretValue = std::getenv("CLOUDINARY_API_SECRET");
    if (cloudNameValue == nullptr || apiKeyValue == nullptr || apiSecretValue == nullptr ||
        *apiKeyValue == '\0' || *apiSecretValue == '\0')
    {
        return {UploadError::NotConfigured, {}, {}};
    }

    const std::string cloudName(cloudNameValue);
    const std::string apiKey(apiKeyValue);
    const std::string apiSecret(apiSecretValue);
    if (!isValidCloudName(cloudName) || (purpose != "profile" && purpose != "product"))
    {
        return {UploadError::NotConfigured, {}, {}};
    }

    const std::string folder = "marketplace/" + purpose;
    const auto timestamp = std::to_string(std::time(nullptr));
    std::array<unsigned char, 16> randomBytes{};
    std::array<char, 33> randomId{};
    randombytes_buf(randomBytes.data(), randomBytes.size());
    sodium_bin2hex(randomId.data(), randomId.size(), randomBytes.data(), randomBytes.size());
    const std::string publicId = "image-" + std::string(randomId.data());
    const auto signature = makeSignature(folder, publicId, timestamp, apiSecret);
    if (signature.empty())
    {
        return {UploadError::Failed, {}, {}};
    }

    const std::string url = "https://api.cloudinary.com/v1_1/" + cloudName + "/image/upload";
    std::string responseBody;
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(),
                                                             &curl_easy_cleanup);
    if (!curl)
    {
        return {UploadError::Failed, {}, {}};
    }
    std::unique_ptr<curl_mime, decltype(&curl_mime_free)> form(curl_mime_init(curl.get()),
                                                               &curl_mime_free);
    if (!form)
    {
        return {UploadError::Failed, {}, {}};
    }

    auto *filePart = curl_mime_addpart(form.get());
    if (filePart == nullptr || curl_mime_name(filePart, "file") != CURLE_OK ||
        curl_mime_filename(filePart, fileNameForMimeType(mimeType).c_str()) != CURLE_OK ||
        curl_mime_type(filePart, mimeType.c_str()) != CURLE_OK ||
        curl_mime_data(filePart, imageBytes.data(), imageBytes.size()) != CURLE_OK ||
        !addField(form.get(), "api_key", apiKey) ||
        !addField(form.get(), "timestamp", timestamp) ||
        !addField(form.get(), "folder", folder) ||
        !addField(form.get(), "public_id", publicId) ||
        !addField(form.get(), "signature", signature))
    {
        return {UploadError::Failed, {}, {}};
    }

    if (curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str()) != CURLE_OK ||
        curl_easy_setopt(curl.get(), CURLOPT_MIMEPOST, form.get()) != CURLE_OK ||
        curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, appendResponse) != CURLE_OK ||
        curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &responseBody) != CURLE_OK ||
        curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 10L) != CURLE_OK ||
        curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 30L) != CURLE_OK ||
        curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L) != CURLE_OK ||
        curl_easy_setopt(curl.get(), CURLOPT_SSL_VERIFYPEER, 1L) != CURLE_OK ||
        curl_easy_setopt(curl.get(), CURLOPT_SSL_VERIFYHOST, 2L) != CURLE_OK ||
        curl_easy_perform(curl.get()) != CURLE_OK)
    {
        return {UploadError::Failed, {}, {}};
    }

    long responseCode = 0;
    if (curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &responseCode) != CURLE_OK ||
        responseCode < 200 || responseCode >= 300)
    {
        return {UploadError::Failed, {}, {}};
    }

    Json::CharReaderBuilder readerBuilder;
    std::unique_ptr<Json::CharReader> reader(readerBuilder.newCharReader());
    Json::Value cloudinaryResponse;
    std::string parseErrors;
    if (!reader->parse(responseBody.data(),
                       responseBody.data() + responseBody.size(),
                       &cloudinaryResponse,
                       &parseErrors))
    {
        return {UploadError::Failed, {}, {}};
    }

    const std::string imageUrl = cloudinaryResponse["secure_url"].asString();
    const std::string returnedPublicId = cloudinaryResponse["public_id"].asString();
    if (imageUrl.rfind("https://", 0) != 0 || returnedPublicId.empty())
    {
        return {UploadError::Failed, {}, {}};
    }
    return {UploadError::None, imageUrl, returnedPublicId};
}
}  // namespace CloudinaryService