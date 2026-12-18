#include "AuthController.h"

#include "../services/PasswordService.h"

#include <algorithm>
#include <cctype>
#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace
{
using ResponseCallback = std::function<void(const drogon::HttpResponsePtr &)>;

std::string trim(const std::string &value)
{
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
    {
        return {};
    }

    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

std::string normalizeEmail(std::string email)
{
    std::transform(email.begin(), email.end(), email.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    return email;
}

bool isValidEmail(const std::string &email)
{
    const auto at = email.find('@');
    return email.size() <= 320 && at != std::string::npos && at > 0 &&
           at == email.rfind('@') && at + 1 < email.size() &&
           email.find('.', at) != std::string::npos &&
           email.find_first_of(" \t\r\n") == std::string::npos;
}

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

Json::Value makeUserResponse(long long id,
                             const std::string &fullName,
                             const std::string &email,
                             const std::string &profileImageUrl)
{
    Json::Value body;
    body["id"] = Json::Int64(id);
    body["full_name"] = fullName;
    body["email"] = email;
    body["profile_image_url"] = profileImageUrl;
    return body;
}

void registerUser(const std::shared_ptr<drogon::orm::DbClient> &database,
                  const drogon::HttpRequestPtr &request,
                  ResponseCallback &&callback)
{
    const auto json = request->getJsonObject();
    if (!json)
    {
        sendError(callback, drogon::k400BadRequest, "A JSON request body is required.");
        return;
    }

    const std::string fullName = trim((*json)["full_name"].asString());
    const std::string email = normalizeEmail(trim((*json)["email"].asString()));
    const std::string password = (*json)["password"].asString();

    if (fullName.empty() || fullName.size() > 150)
    {
        sendError(callback, drogon::k400BadRequest,
                  "Full name must be between 1 and 150 characters.");
        return;
    }
    if (!isValidEmail(email))
    {
        sendError(callback, drogon::k400BadRequest, "Enter a valid email address.");
        return;
    }
    if (password.size() < 12 || password.size() > 128)
    {
        sendError(callback, drogon::k400BadRequest,
                  "Password must be between 12 and 128 characters.");
        return;
    }

    const auto passwordHash = PasswordService::hashPassword(password);
    if (!passwordHash)
    {
        sendError(callback, drogon::k500InternalServerError,
                  "Could not securely process the password.");
        return;
    }

    auto responder = std::make_shared<ResponseCallback>(std::move(callback));
    database->execSqlAsync(
        "INSERT INTO users (full_name, email, password_hash) "
        "VALUES ($1, $2, $3) ON CONFLICT (email) DO NOTHING "
        "RETURNING id, full_name, email, COALESCE(profile_image_url, '') AS profile_image_url",
        [request, responder](const drogon::orm::Result &result) {
            if (result.size() == 0)
            {
                sendError(*responder, drogon::k409Conflict,
                          "An account with that email already exists.");
                return;
            }

            const auto id = result[0]["id"].as<long long>();
            const auto fullName = result[0]["full_name"].as<std::string>();
            const auto email = result[0]["email"].as<std::string>();
            const auto profileImageUrl = result[0]["profile_image_url"].as<std::string>();
            const auto session = request->session();
            session->erase("user_id");
            session->insert("user_id", std::to_string(id));
            session->changeSessionIdToClient();
            auto response = drogon::HttpResponse::newHttpJsonResponse(
                makeUserResponse(id, fullName, email, profileImageUrl));
            response->setStatusCode(drogon::k201Created);
            (*responder)(response);
        },
        [responder](const drogon::orm::DrogonDbException &) {
            sendError(*responder, drogon::k503ServiceUnavailable,
                      "The account service is temporarily unavailable.");
        },
        fullName,
        email,
        *passwordHash);
}

void loginUser(const std::shared_ptr<drogon::orm::DbClient> &database,
               const drogon::HttpRequestPtr &request,
               ResponseCallback &&callback)
{
    const auto json = request->getJsonObject();
    if (!json)
    {
        sendError(callback, drogon::k400BadRequest, "A JSON request body is required.");
        return;
    }

    const std::string email = normalizeEmail(trim((*json)["email"].asString()));
    const std::string password = (*json)["password"].asString();
    if (!isValidEmail(email) || password.empty() || password.size() > 128)
    {
        sendError(callback, drogon::k400BadRequest, "Email or password is invalid.");
        return;
    }

    auto responder = std::make_shared<ResponseCallback>(std::move(callback));
    database->execSqlAsync(
        "SELECT id, full_name, email, password_hash, "
        "COALESCE(profile_image_url, '') AS profile_image_url "
        "FROM users WHERE email = $1 LIMIT 1",
        [request, responder, password](const drogon::orm::Result &result) {
            if (result.size() == 0)
            {
                sendError(*responder, drogon::k401Unauthorized,
                          "Email or password is incorrect.");
                return;
            }

            const auto storedHash = result[0]["password_hash"].as<std::string>();
            if (!PasswordService::verifyPassword(password, storedHash))
            {
                sendError(*responder, drogon::k401Unauthorized,
                          "Email or password is incorrect.");
                return;
            }

            const auto id = result[0]["id"].as<long long>();
            const auto fullName = result[0]["full_name"].as<std::string>();
            const auto email = result[0]["email"].as<std::string>();
            const auto profileImageUrl = result[0]["profile_image_url"].as<std::string>();
            const auto session = request->session();
            session->erase("user_id");
            session->insert("user_id", std::to_string(id));
            session->changeSessionIdToClient();
            (*responder)(drogon::HttpResponse::newHttpJsonResponse(
                makeUserResponse(id, fullName, email, profileImageUrl)));
        },
        [responder](const drogon::orm::DrogonDbException &) {
            sendError(*responder, drogon::k503ServiceUnavailable,
                      "The account service is temporarily unavailable.");
        },
        email);
}

void currentUser(const std::shared_ptr<drogon::orm::DbClient> &database,
                 const drogon::HttpRequestPtr &request,
                 ResponseCallback &&callback)
{
    const auto session = request->session();
    if (!session->find("user_id"))
    {
        sendError(callback, drogon::k401Unauthorized, "Please log in first.");
        return;
    }

    const auto userId = session->get<std::string>("user_id");
    auto responder = std::make_shared<ResponseCallback>(std::move(callback));
    database->execSqlAsync(
        "SELECT id, full_name, email, COALESCE(profile_image_url, '') AS profile_image_url "
        "FROM users WHERE id = $1 LIMIT 1",
        [request, responder](const drogon::orm::Result &result) {
            if (result.size() == 0)
            {
                request->session()->erase("user_id");
                sendError(*responder, drogon::k401Unauthorized,
                          "Please log in again.");
                return;
            }

            const auto id = result[0]["id"].as<long long>();
            const auto fullName = result[0]["full_name"].as<std::string>();
            const auto email = result[0]["email"].as<std::string>();
            const auto profileImageUrl = result[0]["profile_image_url"].as<std::string>();
            (*responder)(drogon::HttpResponse::newHttpJsonResponse(
                makeUserResponse(id, fullName, email, profileImageUrl)));
        },
        [responder](const drogon::orm::DrogonDbException &) {
            sendError(*responder, drogon::k503ServiceUnavailable,
                      "The account service is temporarily unavailable.");
        },
        userId);
}

void updateProfile(const std::shared_ptr<drogon::orm::DbClient> &database,
                   const drogon::HttpRequestPtr &request,
                   ResponseCallback &&callback)
{
    const auto session = request->session();
    if (!session->find("user_id"))
    {
        sendError(callback, drogon::k401Unauthorized, "Please log in first.");
        return;
    }
    const auto json = request->getJsonObject();
    if (!json || !(*json)["full_name"].isString())
    {
        sendError(callback, drogon::k400BadRequest,
                  "A JSON body with a full_name is required.");
        return;
    }

    const auto fullName = trim((*json)["full_name"].asString());
    if (fullName.empty() || fullName.size() > 150)
    {
        sendError(callback, drogon::k400BadRequest,
                  "Full name must be between 1 and 150 characters.");
        return;
    }

    const auto userId = session->get<std::string>("user_id");
    auto responder = std::make_shared<ResponseCallback>(std::move(callback));
    database->execSqlAsync(
        "UPDATE users SET full_name = $1 WHERE id = $2 "
        "RETURNING id, full_name, email, COALESCE(profile_image_url, '') AS profile_image_url",
        [responder](const drogon::orm::Result &result) {
            if (result.size() == 0)
            {
                sendError(*responder, drogon::k401Unauthorized, "Please log in again.");
                return;
            }
            (*responder)(drogon::HttpResponse::newHttpJsonResponse(makeUserResponse(
                result[0]["id"].as<long long>(),
                result[0]["full_name"].as<std::string>(),
                result[0]["email"].as<std::string>(),
                result[0]["profile_image_url"].as<std::string>())));
        },
        [responder](const drogon::orm::DrogonDbException &) {
            sendError(*responder, drogon::k503ServiceUnavailable,
                      "Your profile could not be updated right now.");
        },
        fullName,
        userId);
}

void logoutUser(const drogon::HttpRequestPtr &request, ResponseCallback &&callback)
{
    request->session()->erase("user_id");
    Json::Value body;
    body["message"] = "Logged out.";
    callback(drogon::HttpResponse::newHttpJsonResponse(body));
}
}  // namespace

void registerAuthRoutes(const std::shared_ptr<drogon::orm::DbClient> &database)
{
    drogon::app().registerHandler(
        "/api/auth/register",
        [database](const drogon::HttpRequestPtr &request, ResponseCallback &&callback) {
            registerUser(database, request, std::move(callback));
        },
        {drogon::Post});

    drogon::app().registerHandler(
        "/api/auth/login",
        [database](const drogon::HttpRequestPtr &request, ResponseCallback &&callback) {
            loginUser(database, request, std::move(callback));
        },
        {drogon::Post});

    drogon::app().registerHandler(
        "/api/auth/me",
        [database](const drogon::HttpRequestPtr &request, ResponseCallback &&callback) {
            currentUser(database, request, std::move(callback));
        },
        {drogon::Get});

    drogon::app().registerHandler(
        "/api/auth/profile",
        [database](const drogon::HttpRequestPtr &request, ResponseCallback &&callback) {
            updateProfile(database, request, std::move(callback));
        },
        {drogon::Put});

    drogon::app().registerHandler(
        "/api/auth/logout",
        [](const drogon::HttpRequestPtr &request, ResponseCallback &&callback) {
            logoutUser(request, std::move(callback));
        },
        {drogon::Post});
}