#include "ImageController.h"

#include "../services/CloudinaryService.h"

#include <drogon/MultiPart.h>

#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>

namespace
{
using ResponseCallback = std::function<void(const drogon::HttpResponsePtr &)>;

void sendError(const ResponseCallback &callback,
               drogon::HttpStatusCode status,
               const std::string &message)
{
    Json::Value body;
    body["error"] = message;
    auto response = drogon::HttpResponse::newHttpJsonResponse(body);
    response->setStatusCode(status);
    callback(response);
}

void sendUploadResult(const std::shared_ptr<drogon::orm::DbClient> &database,
                      const std::shared_ptr<ResponseCallback> &callback,
                      const drogon::SessionPtr &session,
                      const std::string &userId,
                      const std::string &purpose,
                      const CloudinaryService::UploadResult &upload)
{
    if (upload.error == CloudinaryService::UploadError::NotConfigured)
    {
        sendError(*callback, drogon::k503ServiceUnavailable,
                  "Image uploads are not configured on the server.");
        return;
    }
    if (upload.error != CloudinaryService::UploadError::None)
    {
        sendError(*callback, drogon::k502BadGateway,
                  "The image storage service could not complete the upload.");
        return;
    }

    if (purpose == "product")
    {
        Json::Value body;
        body["image_url"] = upload.imageUrl;
        body["image_public_id"] = upload.publicId;
        auto response = drogon::HttpResponse::newHttpJsonResponse(body);
        response->setStatusCode(drogon::k201Created);
        (*callback)(response);
        return;
    }

    database->execSqlAsync(
        "UPDATE users SET profile_image_url = $1, profile_image_public_id = $2 "
        "WHERE id = $3 RETURNING id",
        [callback, session, upload](const drogon::orm::Result &result) {
            if (result.size() == 0)
            {
                session->erase("user_id");
                sendError(*callback, drogon::k401Unauthorized,
                          "Please log in again before uploading an image.");
                return;
            }

            Json::Value body;
            body["image_url"] = upload.imageUrl;
            body["image_public_id"] = upload.publicId;
            (*callback)(drogon::HttpResponse::newHttpJsonResponse(body));
        },
        [callback](const drogon::orm::DrogonDbException &) {
            sendError(*callback, drogon::k503ServiceUnavailable,
                      "The profile could not be updated right now.");
        },
        upload.imageUrl,
        upload.publicId,
        userId);
}

void uploadImage(const std::shared_ptr<drogon::orm::DbClient> &database,
                 const drogon::HttpRequestPtr &request,
                 ResponseCallback &&callback)
{
    const auto session = request->session();
    if (!session->find("user_id"))
    {
        sendError(callback, drogon::k401Unauthorized, "Please log in first.");
        return;
    }

    drogon::MultiPartParser parser;
    if (parser.parse(request) != 0)
    {
        sendError(callback, drogon::k400BadRequest,
                  "The request must contain a valid image upload.");
        return;
    }

    const auto purpose = parser.getParameter("purpose");
    if (purpose != "profile" && purpose != "product")
    {
        sendError(callback, drogon::k400BadRequest,
                  "Purpose must be either profile or product.");
        return;
    }

    const auto &files = parser.getFiles();
    if (files.size() != 1 || files.front().getItemName() != "image")
    {
        sendError(callback, drogon::k400BadRequest,
                  "Upload exactly one file using the image field.");
        return;
    }

    const auto &file = files.front();
    constexpr size_t maxImageSize = 5 * 1024 * 1024;
    if (file.fileLength() == 0 || file.fileLength() > maxImageSize)
    {
        sendError(callback, drogon::k413RequestEntityTooLarge,
                  "Image files must be smaller than 5 MiB.");
        return;
    }

    const auto imageBytes = file.fileContent();
    const std::string mimeType = CloudinaryService::detectImageMimeType(imageBytes);
    if (mimeType.empty())
    {
        sendError(callback, drogon::k415UnsupportedMediaType,
                  "Use a valid PNG, JPEG, GIF, or WebP image.");
        return;
    }

    const std::string userId = session->get<std::string>("user_id");
    const std::string imageCopy(imageBytes.data(), imageBytes.size());
    auto responder = std::make_shared<ResponseCallback>(std::move(callback));
    auto *eventLoop = drogon::app().getLoop();

    std::thread([database,
                 responder,
                 session,
                 userId,
                 purpose,
                 mimeType,
                 imageCopy,
                 eventLoop]() {
        const auto upload = CloudinaryService::uploadImage(imageCopy, mimeType, purpose);
        eventLoop->queueInLoop([database, responder, session, userId, purpose, upload]() {
            sendUploadResult(database, responder, session, userId, purpose, upload);
        });
    }).detach();
}
}  // namespace

void registerImageUploadRoutes(const std::shared_ptr<drogon::orm::DbClient> &database)
{
    drogon::app().registerHandler(
        "/api/uploads/images",
        [database](const drogon::HttpRequestPtr &request, ResponseCallback &&callback) {
            uploadImage(database, request, std::move(callback));
        },
        {drogon::Post});
}