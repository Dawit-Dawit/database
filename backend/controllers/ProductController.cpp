#include "ProductController.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iomanip>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace
{
using ResponseCallback = std::function<void(const drogon::HttpResponsePtr &)>;

struct ProductInput
{
    std::string name;
    std::string description;
    std::string price;
    int quantity = 0;
    std::string imageUrl;
    std::string imagePublicId;
};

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

bool readProductInput(const Json::Value &json, ProductInput &product, std::string &error)
{
    if (!json.isObject() || !json["name"].isString() ||
        !json["description"].isString() || !json["price"].isNumeric() ||
        !json["quantity"].isInt())
    {
        error = "Provide name, description, numeric price, and whole-number quantity.";
        return false;
    }

    product.name = trim(json["name"].asString());
    product.description = trim(json["description"].asString());
    const double price = json["price"].asDouble();
    product.quantity = json["quantity"].asInt();

    if (product.name.empty() || product.name.size() > 200)
    {
        error = "Product name must be between 1 and 200 characters.";
        return false;
    }
    if (product.description.empty() || product.description.size() > 5000)
    {
        error = "Description must be between 1 and 5000 characters.";
        return false;
    }
    if (!std::isfinite(price) || price <= 0 || price > 9999999999.99)
    {
        error = "Price must be greater than zero and no more than 9999999999.99.";
        return false;
    }
    if (std::abs(price * 100.0 - std::round(price * 100.0)) > 0.000001)
    {
        error = "Price can have no more than two decimal places.";
        return false;
    }
    if (product.quantity < 0)
    {
        error = "Quantity cannot be negative.";
        return false;
    }

    std::ostringstream priceText;
    priceText << std::fixed << std::setprecision(2) << price;
    product.price = priceText.str();

    if (json.isMember("image_url") && !json["image_url"].isNull())
    {
        if (!json["image_url"].isString())
        {
            error = "Image URL must be a string.";
            return false;
        }
        product.imageUrl = json["image_url"].asString();
    }
    if (json.isMember("image_public_id") && !json["image_public_id"].isNull())
    {
        if (!json["image_public_id"].isString())
        {
            error = "Image public ID must be a string.";
            return false;
        }
        product.imagePublicId = json["image_public_id"].asString();
    }

    if (product.imageUrl.empty() != product.imagePublicId.empty())
    {
        error = "Image URL and public ID must both be provided, or both be empty.";
        return false;
    }
    if (!product.imageUrl.empty())
    {
        const char *cloudNameValue = std::getenv("CLOUDINARY_CLOUD_NAME");
        if (cloudNameValue == nullptr || *cloudNameValue == '\0')
        {
            error = "Cloudinary is not configured for product images.";
            return false;
        }
        const std::string expectedUrlPrefix =
            "https://res.cloudinary.com/" + std::string(cloudNameValue) + "/image/upload/";
        constexpr std::string_view expectedPublicIdPrefix = "marketplace/product/image-";
        const bool validPublicId = product.imagePublicId.rfind(expectedPublicIdPrefix, 0) == 0 &&
                                   std::all_of(product.imagePublicId.begin(),
                                               product.imagePublicId.end(),
                                               [](unsigned char character) {
                                                   return std::isalnum(character) ||
                                                          character == '/' || character == '-' ||
                                                          character == '_';
                                               });
        if (product.imageUrl.rfind(expectedUrlPrefix, 0) != 0 || !validPublicId ||
            product.imageUrl.size() > 2048)
        {
            error = "Product image must come from this application's Cloudinary upload.";
            return false;
        }
    }
    return true;
}

bool getUserId(const drogon::HttpRequestPtr &request, std::string &userId)
{
    const auto session = request->session();
    if (!session->find("user_id"))
    {
        return false;
    }
    userId = session->get<std::string>("user_id");
    return !userId.empty();
}

bool parsePositiveId(const std::string &text, std::string &id)
{
    long long value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || value <= 0)
    {
        return false;
    }
    id = std::to_string(value);
    return true;
}

Json::Value productToJson(const drogon::orm::Result &result, size_t index)
{
    const auto &row = result[index];
    Json::Value product;
    product["id"] = Json::Int64(row["id"].as<long long>());
    product["name"] = row["name"].as<std::string>();
    product["description"] = row["description"].as<std::string>();
    product["price"] = row["price"].as<double>();
    product["quantity"] = row["quantity"].as<int>();
    product["image_url"] = row["image_url"].as<std::string>();
    product["image_public_id"] = row["image_public_id"].as<std::string>();
    return product;
}

bool parsePageNumber(const std::string &text, int defaultValue, int maximum, int &value)
{
    if (text.empty())
    {
        value = defaultValue;
        return true;
    }

    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() &&
           value >= 0 && value <= maximum;
}

void listAvailableProducts(const std::shared_ptr<drogon::orm::DbClient> &database,
                           const drogon::HttpRequestPtr &request,
                           ResponseCallback &&callback)
{
    const std::string search = trim(request->getParameter("search"));
    int limit = 20;
    int offset = 0;
    if (search.size() > 100 ||
        !parsePageNumber(request->getParameter("limit"), 20, 50, limit) || limit == 0 ||
        !parsePageNumber(request->getParameter("offset"), 0, 1000000, offset))
    {
        sendError(callback, drogon::k400BadRequest,
                  "Search must be at most 100 characters; limit must be 1-50 and offset 0-1000000.");
        return;
    }

    auto responder = std::make_shared<ResponseCallback>(std::move(callback));
    database->execSqlAsync(
        "SELECT p.id, p.name, p.description, p.price, p.quantity, "
        "COALESCE(p.image_url, '') AS image_url, "
        "COALESCE(p.image_public_id, '') AS image_public_id, "
        "u.full_name AS seller_name "
        "FROM products p JOIN users u ON u.id = p.seller_id "
        "WHERE p.quantity > 0 AND "
        "($1 = '' OR POSITION(LOWER($1) IN LOWER(p.name)) > 0) "
        "ORDER BY p.created_at DESC LIMIT $2 OFFSET $3",
        [responder, limit, offset](const drogon::orm::Result &result) {
            Json::Value body;
            body["products"] = Json::arrayValue;
            body["limit"] = limit;
            body["offset"] = offset;
            for (size_t index = 0; index < result.size(); ++index)
            {
                auto product = productToJson(result, index);
                product["seller_name"] = result[index]["seller_name"].as<std::string>();
                body["products"].append(std::move(product));
            }
            (*responder)(drogon::HttpResponse::newHttpJsonResponse(body));
        },
        [responder](const drogon::orm::DrogonDbException &) {
            sendError(*responder, drogon::k503ServiceUnavailable,
                      "Products could not be loaded right now.");
        },
        search,
        limit,
        offset);
}

void getProductDetails(const std::shared_ptr<drogon::orm::DbClient> &database,
                       const drogon::HttpRequestPtr &,
                       ResponseCallback &&callback,
                       const std::string &rawProductId)
{
    std::string productId;
    if (!parsePositiveId(rawProductId, productId))
    {
        sendError(callback, drogon::k400BadRequest, "Product ID must be a positive number.");
        return;
    }

    auto responder = std::make_shared<ResponseCallback>(std::move(callback));
    database->execSqlAsync(
        "SELECT p.id, p.name, p.description, p.price, p.quantity, "
        "COALESCE(p.image_url, '') AS image_url, "
        "COALESCE(p.image_public_id, '') AS image_public_id, "
        "u.full_name AS seller_name "
        "FROM products p JOIN users u ON u.id = p.seller_id WHERE p.id = $1",
        [responder](const drogon::orm::Result &result) {
            if (result.size() == 0)
            {
                sendError(*responder, drogon::k404NotFound, "Product was not found.");
                return;
            }
            Json::Value body;
            body["product"] = productToJson(result, 0);
            body["product"]["seller_name"] = result[0]["seller_name"].as<std::string>();
            (*responder)(drogon::HttpResponse::newHttpJsonResponse(body));
        },
        [responder](const drogon::orm::DrogonDbException &) {
            sendError(*responder, drogon::k503ServiceUnavailable,
                      "Product details could not be loaded right now.");
        },
        productId);
}

void createProduct(const std::shared_ptr<drogon::orm::DbClient> &database,
                   const drogon::HttpRequestPtr &request,
                   ResponseCallback &&callback)
{
    std::string userId;
    if (!getUserId(request, userId))
    {
        sendError(callback, drogon::k401Unauthorized, "Please log in first.");
        return;
    }
    const auto json = request->getJsonObject();
    if (!json)
    {
        sendError(callback, drogon::k400BadRequest, "A JSON request body is required.");
        return;
    }
    ProductInput product;
    std::string validationError;
    if (!readProductInput(*json, product, validationError))
    {
        sendError(callback, drogon::k400BadRequest, validationError);
        return;
    }

    auto responder = std::make_shared<ResponseCallback>(std::move(callback));
    database->execSqlAsync(
        "INSERT INTO products "
        "(seller_id, name, description, price, quantity, image_url, image_public_id) "
        "VALUES ($1, $2, $3, $4, $5, NULLIF($6, ''), NULLIF($7, '')) "
        "RETURNING id, name, description, price, quantity, "
        "COALESCE(image_url, '') AS image_url, "
        "COALESCE(image_public_id, '') AS image_public_id",
        [responder](const drogon::orm::Result &result) {
            auto response = drogon::HttpResponse::newHttpJsonResponse(productToJson(result, 0));
            response->setStatusCode(drogon::k201Created);
            (*responder)(response);
        },
        [responder](const drogon::orm::DrogonDbException &) {
            sendError(*responder, drogon::k503ServiceUnavailable,
                      "The product could not be saved right now.");
        },
        userId,
        product.name,
        product.description,
        product.price,
        product.quantity,
        product.imageUrl,
        product.imagePublicId);
}

void listMyProducts(const std::shared_ptr<drogon::orm::DbClient> &database,
                    const drogon::HttpRequestPtr &request,
                    ResponseCallback &&callback)
{
    std::string userId;
    if (!getUserId(request, userId))
    {
        sendError(callback, drogon::k401Unauthorized, "Please log in first.");
        return;
    }

    auto responder = std::make_shared<ResponseCallback>(std::move(callback));
    database->execSqlAsync(
        "SELECT id, name, description, price, quantity, "
        "COALESCE(image_url, '') AS image_url, "
        "COALESCE(image_public_id, '') AS image_public_id "
        "FROM products WHERE seller_id = $1 ORDER BY created_at DESC",
        [responder](const drogon::orm::Result &result) {
            Json::Value body;
            body["products"] = Json::arrayValue;
            for (size_t index = 0; index < result.size(); ++index)
            {
                body["products"].append(productToJson(result, index));
            }
            (*responder)(drogon::HttpResponse::newHttpJsonResponse(body));
        },
        [responder](const drogon::orm::DrogonDbException &) {
            sendError(*responder, drogon::k503ServiceUnavailable,
                      "Your products could not be loaded right now.");
        },
        userId);
}

void updateProduct(const std::shared_ptr<drogon::orm::DbClient> &database,
                   const drogon::HttpRequestPtr &request,
                   ResponseCallback &&callback,
                   const std::string &rawProductId)
{
    std::string userId;
    std::string productId;
    if (!getUserId(request, userId))
    {
        sendError(callback, drogon::k401Unauthorized, "Please log in first.");
        return;
    }
    if (!parsePositiveId(rawProductId, productId))
    {
        sendError(callback, drogon::k400BadRequest, "Product ID must be a positive number.");
        return;
    }
    const auto json = request->getJsonObject();
    if (!json)
    {
        sendError(callback, drogon::k400BadRequest, "A JSON request body is required.");
        return;
    }
    ProductInput product;
    std::string validationError;
    if (!readProductInput(*json, product, validationError))
    {
        sendError(callback, drogon::k400BadRequest, validationError);
        return;
    }

    auto responder = std::make_shared<ResponseCallback>(std::move(callback));
    // Match both IDs so one seller cannot edit another seller's product.
    database->execSqlAsync(
        "UPDATE products SET name = $1, description = $2, price = $3, quantity = $4, "
        "image_url = NULLIF($5, ''), image_public_id = NULLIF($6, ''), "
        "updated_at = CURRENT_TIMESTAMP "
        "WHERE id = $7 AND seller_id = $8 "
        "RETURNING id, name, description, price, quantity, "
        "COALESCE(image_url, '') AS image_url, "
        "COALESCE(image_public_id, '') AS image_public_id",
        [responder](const drogon::orm::Result &result) {
            if (result.size() == 0)
            {
                sendError(*responder, drogon::k404NotFound,
                          "Product was not found or you do not own it.");
                return;
            }
            (*responder)(drogon::HttpResponse::newHttpJsonResponse(productToJson(result, 0)));
        },
        [responder](const drogon::orm::DrogonDbException &) {
            sendError(*responder, drogon::k503ServiceUnavailable,
                      "The product could not be updated right now.");
        },
        product.name,
        product.description,
        product.price,
        product.quantity,
        product.imageUrl,
        product.imagePublicId,
        productId,
        userId);
}

void deleteProduct(const std::shared_ptr<drogon::orm::DbClient> &database,
                   const drogon::HttpRequestPtr &request,
                   ResponseCallback &&callback,
                   const std::string &rawProductId)
{
    std::string userId;
    std::string productId;
    if (!getUserId(request, userId))
    {
        sendError(callback, drogon::k401Unauthorized, "Please log in first.");
        return;
    }
    if (!parsePositiveId(rawProductId, productId))
    {
        sendError(callback, drogon::k400BadRequest, "Product ID must be a positive number.");
        return;
    }

    auto responder = std::make_shared<ResponseCallback>(std::move(callback));
    // Match both IDs so one seller cannot delete another seller's product.
    database->execSqlAsync(
        "DELETE FROM products WHERE id = $1 AND seller_id = $2 RETURNING id",
        [responder](const drogon::orm::Result &result) {
            if (result.size() == 0)
            {
                sendError(*responder, drogon::k404NotFound,
                          "Product was not found or you do not own it.");
                return;
            }
            auto response = drogon::HttpResponse::newHttpResponse();
            response->setStatusCode(drogon::k204NoContent);
            (*responder)(response);
        },
        [responder](const drogon::orm::DrogonDbException &) {
            sendError(*responder, drogon::k503ServiceUnavailable,
                      "The product could not be deleted right now.");
        },
        productId,
        userId);
}
}  // namespace

void registerProductRoutes(const std::shared_ptr<drogon::orm::DbClient> &database)
{
    drogon::app().registerHandler(
        "/api/products",
        [database](const drogon::HttpRequestPtr &request, ResponseCallback &&callback) {
            listAvailableProducts(database, request, std::move(callback));
        },
        {drogon::Get});

    drogon::app().registerHandler(
        "/api/products",
        [database](const drogon::HttpRequestPtr &request, ResponseCallback &&callback) {
            createProduct(database, request, std::move(callback));
        },
        {drogon::Post});

    drogon::app().registerHandler(
        "/api/products/mine",
        [database](const drogon::HttpRequestPtr &request, ResponseCallback &&callback) {
            listMyProducts(database, request, std::move(callback));
        },
        {drogon::Get});

    drogon::app().registerHandler(
        "/api/products/{1}",
        [database](const drogon::HttpRequestPtr &request,
                   ResponseCallback &&callback,
                   const std::string &productId) {
            getProductDetails(database, request, std::move(callback), productId);
        },
        {drogon::Get});

    drogon::app().registerHandler(
        "/api/products/{1}",
        [database](const drogon::HttpRequestPtr &request,
                   ResponseCallback &&callback,
                   const std::string &productId) {
            updateProduct(database, request, std::move(callback), productId);
        },
        {drogon::Put});

    drogon::app().registerHandler(
        "/api/products/{1}",
        [database](const drogon::HttpRequestPtr &request,
                   ResponseCallback &&callback,
                   const std::string &productId) {
            deleteProduct(database, request, std::move(callback), productId);
        },
        {drogon::Delete});
}