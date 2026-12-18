#include <drogon/drogon.h>
#include <curl/curl.h>
#include <sodium.h>

#include "controllers/AuthController.h"
#include "controllers/CartController.h"
#include "controllers/ImageController.h"
#include "controllers/OrderController.h"
#include "controllers/ProductController.h"

#include <cstdlib>
#include <functional>
#include <iostream>
#include <memory>
#include <utility>

int main()
{
    if (sodium_init() < 0)
    {
        std::cerr << "Could not initialize the password hashing library.\n";
        return 1;
    }
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
    {
        std::cerr << "Could not initialize the image upload library.\n";
        return 1;
    }

    const char *connectionString = std::getenv("DATABASE_URL");
    if (connectionString == nullptr || *connectionString == '\0')
    {
        std::cerr << "DATABASE_URL is not set. Set it before starting the server.\n";
        return 1;
    }

    auto database = drogon::orm::DbClient::newPgClient(connectionString, 1, false);

    drogon::app().enableSession(3600, drogon::Cookie::SameSite::kLax);
    drogon::app().setClientMaxBodySize(6 * 1024 * 1024);
    registerAuthRoutes(database);
    registerCartRoutes(database);
    registerImageUploadRoutes(database);
    registerOrderRoutes(database);
    registerProductRoutes(database);

    drogon::app().setDocumentRoot("../frontend");
    drogon::app().setHomePage("index.html");

    drogon::app().registerHandler(
        "/api/health",
        [database](const drogon::HttpRequestPtr &,
                   std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
            auto responder = std::make_shared<
                std::function<void(const drogon::HttpResponsePtr &)>>(std::move(callback));

            database->execSqlAsync(
                "SELECT 1",
                [responder](const drogon::orm::Result &) {
                    Json::Value body;
                    body["api"] = "ok";
                    body["database"] = "connected";
                    (*responder)(drogon::HttpResponse::newHttpJsonResponse(body));
                },
                [responder](const drogon::orm::DrogonDbException &) {
                    Json::Value body;
                    body["api"] = "ok";
                    body["database"] = "unavailable";
                    auto response = drogon::HttpResponse::newHttpJsonResponse(body);
                    response->setStatusCode(drogon::k503ServiceUnavailable);
                    (*responder)(response);
                });
        });

    drogon::app().addListener("127.0.0.1", 8080);
    drogon::app().run();
    curl_global_cleanup();
}