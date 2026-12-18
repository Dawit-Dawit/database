#include "CartController.h"

#include <charconv>
#include <functional>
#include <memory>
#include <string>
#include <system_error>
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

bool readPositiveInteger(const Json::Value &value, int &number)
{
    if (!value.isInt() || value.asInt() <= 0)
    {
        return false;
    }
    number = value.asInt();
    return true;
}

void getCart(const std::shared_ptr<drogon::orm::DbClient> &database,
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
        "SELECT ci.product_id, p.name, p.price, ci.quantity, "
        "p.quantity AS available_quantity, "
        "COALESCE(p.image_url, '') AS image_url, "
        "(p.price * ci.quantity) AS line_total, "
        "SUM(p.price * ci.quantity) OVER () AS subtotal "
        "FROM cart_items ci JOIN products p ON p.id = ci.product_id "
        "WHERE ci.user_id = $1 ORDER BY p.name",
        [responder](const drogon::orm::Result &result) {
            Json::Value body;
            body["items"] = Json::arrayValue;
            body["subtotal"] = 0.0;
            for (size_t index = 0; index < result.size(); ++index)
            {
                const auto &row = result[index];
                Json::Value item;
                item["product_id"] = Json::Int64(row["product_id"].as<long long>());
                item["name"] = row["name"].as<std::string>();
                item["price"] = row["price"].as<double>();
                item["quantity"] = row["quantity"].as<int>();
                item["available_quantity"] = row["available_quantity"].as<int>();
                item["image_url"] = row["image_url"].as<std::string>();
                item["line_total"] = row["line_total"].as<double>();
                item["is_available"] = row["available_quantity"].as<int>() >=
                                        row["quantity"].as<int>();
                body["items"].append(std::move(item));
                body["subtotal"] = row["subtotal"].as<double>();
            }
            (*responder)(drogon::HttpResponse::newHttpJsonResponse(body));
        },
        [responder](const drogon::orm::DrogonDbException &) {
            sendError(*responder, drogon::k503ServiceUnavailable,
                      "Your cart could not be loaded right now.");
        },
        userId);
}

void addCartItem(const std::shared_ptr<drogon::orm::DbClient> &database,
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
    if (!json || !(*json)["product_id"].isInt64())
    {
        sendError(callback, drogon::k400BadRequest,
                  "A positive product_id and quantity are required.");
        return;
    }

    std::string productId;
    if (!parsePositiveId(std::to_string((*json)["product_id"].asInt64()), productId))
    {
        sendError(callback, drogon::k400BadRequest, "Product ID must be positive.");
        return;
    }
    int quantity = 1;
    if (json->isMember("quantity") && !readPositiveInteger((*json)["quantity"], quantity))
    {
        sendError(callback, drogon::k400BadRequest, "Quantity must be a positive whole number.");
        return;
    }

    auto responder = std::make_shared<ResponseCallback>(std::move(callback));
    database->execSqlAsync(
        "WITH locked_user AS MATERIALIZED ("
        "SELECT id FROM users WHERE id = $1 FOR UPDATE) "
        "INSERT INTO cart_items (user_id, product_id, quantity) "
        "SELECT u.id, p.id, $3 FROM products p JOIN locked_user u ON u.id = $1 "
        "WHERE p.id = $2 AND p.quantity >= $3 AND p.seller_id <> u.id "
        "ON CONFLICT (user_id, product_id) DO UPDATE "
        "SET quantity = cart_items.quantity + EXCLUDED.quantity "
        "WHERE cart_items.quantity + EXCLUDED.quantity <= "
        "(SELECT quantity FROM products WHERE id = EXCLUDED.product_id) "
        "RETURNING quantity",
        [responder](const drogon::orm::Result &result) {
            if (result.size() == 0)
            {
                sendError(*responder, drogon::k409Conflict,
                          "This item cannot be added: it may be unavailable, your own listing, "
                          "or exceed current stock.");
                return;
            }
            Json::Value body;
            body["message"] = "Item added to cart.";
            body["quantity"] = result[0]["quantity"].as<int>();
            (*responder)(drogon::HttpResponse::newHttpJsonResponse(body));
        },
        [responder](const drogon::orm::DrogonDbException &) {
            sendError(*responder, drogon::k503ServiceUnavailable,
                      "The cart could not be updated right now.");
        },
        userId,
        productId,
        quantity);
}

void setCartQuantity(const std::shared_ptr<drogon::orm::DbClient> &database,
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
        sendError(callback, drogon::k400BadRequest, "Product ID must be positive.");
        return;
    }
    const auto json = request->getJsonObject();
    int quantity = 0;
    if (!json || !readPositiveInteger((*json)["quantity"], quantity))
    {
        sendError(callback, drogon::k400BadRequest, "Quantity must be a positive whole number.");
        return;
    }

    auto responder = std::make_shared<ResponseCallback>(std::move(callback));
    database->execSqlAsync(
        "WITH locked_user AS MATERIALIZED ("
        "SELECT id FROM users WHERE id = $2 FOR UPDATE) "
        "UPDATE cart_items ci SET quantity = $1 "
        "FROM products p, locked_user u WHERE ci.user_id = u.id AND ci.product_id = $3 "
        "AND p.id = ci.product_id AND p.seller_id <> u.id AND p.quantity >= $1 "
        "RETURNING ci.quantity",
        [responder](const drogon::orm::Result &result) {
            if (result.size() == 0)
            {
                sendError(*responder, drogon::k409Conflict,
                          "Cart item was not found, is your own listing, or exceeds stock.");
                return;
            }
            Json::Value body;
            body["quantity"] = result[0]["quantity"].as<int>();
            (*responder)(drogon::HttpResponse::newHttpJsonResponse(body));
        },
        [responder](const drogon::orm::DrogonDbException &) {
            sendError(*responder, drogon::k503ServiceUnavailable,
                      "The cart could not be updated right now.");
        },
        quantity,
        userId,
        productId);
}

void removeCartItem(const std::shared_ptr<drogon::orm::DbClient> &database,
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
        sendError(callback, drogon::k400BadRequest, "Product ID must be positive.");
        return;
    }

    auto responder = std::make_shared<ResponseCallback>(std::move(callback));
    database->execSqlAsync(
        "WITH locked_user AS MATERIALIZED ("
        "SELECT id FROM users WHERE id = $1 FOR UPDATE) "
        "DELETE FROM cart_items ci USING locked_user u "
        "WHERE ci.user_id = u.id AND ci.product_id = $2 RETURNING ci.id",
        [responder](const drogon::orm::Result &result) {
            if (result.size() == 0)
            {
                sendError(*responder, drogon::k404NotFound, "Cart item was not found.");
                return;
            }
            auto response = drogon::HttpResponse::newHttpResponse();
            response->setStatusCode(drogon::k204NoContent);
            (*responder)(response);
        },
        [responder](const drogon::orm::DrogonDbException &) {
            sendError(*responder, drogon::k503ServiceUnavailable,
                      "The cart item could not be removed right now.");
        },
        userId,
        productId);
}
}  // namespace

void registerCartRoutes(const std::shared_ptr<drogon::orm::DbClient> &database)
{
    drogon::app().registerHandler(
        "/api/cart",
        [database](const drogon::HttpRequestPtr &request, ResponseCallback &&callback) {
            getCart(database, request, std::move(callback));
        },
        {drogon::Get});

    drogon::app().registerHandler(
        "/api/cart/items",
        [database](const drogon::HttpRequestPtr &request, ResponseCallback &&callback) {
            addCartItem(database, request, std::move(callback));
        },
        {drogon::Post});

    drogon::app().registerHandler(
        "/api/cart/items/{1}",
        [database](const drogon::HttpRequestPtr &request,
                   ResponseCallback &&callback,
                   const std::string &productId) {
            setCartQuantity(database, request, std::move(callback), productId);
        },
        {drogon::Put});

    drogon::app().registerHandler(
        "/api/cart/items/{1}",
        [database](const drogon::HttpRequestPtr &request,
                   ResponseCallback &&callback,
                   const std::string &productId) {
            removeCartItem(database, request, std::move(callback), productId);
        },
        {drogon::Delete});
}