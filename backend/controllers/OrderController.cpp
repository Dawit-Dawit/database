#include "OrderController.h"

#include <charconv>
#include <functional>
#include <memory>
#include <string>
#include <system_error>
#include <utility>

namespace
{
using ResponseCallback = std::function<void(const drogon::HttpResponsePtr &)>;
constexpr long long maximumOrderTotalCents = 999999999999LL;

struct CheckoutReceipt
{
    std::string orderId;
    std::string totalAmount;
    size_t itemCount = 0;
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

bool moneyTextToCents(const std::string &money, long long &cents)
{
    const auto decimalPoint = money.find('.');
    const std::string wholeText = money.substr(0, decimalPoint);
    std::string fractionText = decimalPoint == std::string::npos
                                   ? std::string{}
                                   : money.substr(decimalPoint + 1);
    if (wholeText.empty() || wholeText.size() > 10 || fractionText.size() > 2)
    {
        return false;
    }
    if (fractionText.empty())
    {
        fractionText = "00";
    }
    else if (fractionText.size() == 1)
    {
        fractionText.push_back('0');
    }

    long long whole = 0;
    int fraction = 0;
    const auto wholeResult = std::from_chars(
        wholeText.data(), wholeText.data() + wholeText.size(), whole);
    const auto fractionResult = std::from_chars(
        fractionText.data(), fractionText.data() + fractionText.size(), fraction);
    if (wholeResult.ec != std::errc{} || wholeResult.ptr != wholeText.data() + wholeText.size() ||
        fractionResult.ec != std::errc{} ||
        fractionResult.ptr != fractionText.data() + fractionText.size() || fraction > 99)
    {
        return false;
    }
    cents = whole * 100 + fraction;
    return cents > 0;
}

std::string centsToMoneyText(long long cents)
{
    const auto whole = cents / 100;
    const auto fraction = cents % 100;
    return std::to_string(whole) + (fraction < 10 ? ".0" : ".") +
           std::to_string(fraction);
}

void failCheckout(const std::shared_ptr<drogon::orm::Transaction> &transaction,
                  const std::shared_ptr<ResponseCallback> &callback,
                  drogon::HttpStatusCode status,
                  const std::string &message)
{
    transaction->rollback();
    sendError(*callback, status, message);
}

void clearCartAndFinish(const std::shared_ptr<drogon::orm::Transaction> &transaction,
                        const std::shared_ptr<ResponseCallback> &callback,
                        const std::shared_ptr<CheckoutReceipt> &receipt,
                        const std::string &userId)
{
    transaction->execSqlAsync(
        "DELETE FROM cart_items WHERE user_id = $1 RETURNING id",
        [transaction, callback, receipt](const drogon::orm::Result &result) {
            if (result.size() != receipt->itemCount)
            {
                failCheckout(transaction, callback, drogon::k409Conflict,
                             "The cart changed during checkout. Please try again.");
            }
        },
        [transaction, callback](const drogon::orm::DrogonDbException &) {
            failCheckout(transaction, callback, drogon::k503ServiceUnavailable,
                         "The cart could not be cleared during checkout.");
        },
        userId);
}

void reduceStock(const std::shared_ptr<drogon::orm::Transaction> &transaction,
                 const std::shared_ptr<ResponseCallback> &callback,
                 const std::shared_ptr<CheckoutReceipt> &receipt,
                 const std::string &userId)
{
    transaction->execSqlAsync(
        "UPDATE products p SET quantity = p.quantity - ci.quantity, "
        "updated_at = CURRENT_TIMESTAMP "
        "FROM cart_items ci WHERE ci.user_id = $1 AND ci.product_id = p.id "
        "AND p.quantity >= ci.quantity RETURNING p.id",
        [transaction, callback, receipt, userId](const drogon::orm::Result &result) {
            if (result.size() != receipt->itemCount)
            {
                failCheckout(transaction, callback, drogon::k409Conflict,
                             "Stock changed during checkout. No order was placed.");
                return;
            }
            clearCartAndFinish(transaction, callback, receipt, userId);
        },
        [transaction, callback](const drogon::orm::DrogonDbException &) {
            failCheckout(transaction, callback, drogon::k503ServiceUnavailable,
                         "Stock could not be updated during checkout.");
        },
        userId);
}

void saveOrderItems(const std::shared_ptr<drogon::orm::Transaction> &transaction,
                    const std::shared_ptr<ResponseCallback> &callback,
                    const std::shared_ptr<CheckoutReceipt> &receipt,
                    const std::string &userId)
{
    transaction->execSqlAsync(
        "INSERT INTO order_items "
        "(order_id, product_id, product_name_snapshot, quantity, unit_price) "
        "SELECT $1, p.id, p.name, ci.quantity, p.price "
        "FROM cart_items ci JOIN products p ON p.id = ci.product_id "
        "WHERE ci.user_id = $2 RETURNING id",
        [transaction, callback, receipt, userId](const drogon::orm::Result &result) {
            if (result.size() != receipt->itemCount)
            {
                failCheckout(transaction, callback, drogon::k409Conflict,
                             "The cart changed during checkout. Please try again.");
                return;
            }
            reduceStock(transaction, callback, receipt, userId);
        },
        [transaction, callback](const drogon::orm::DrogonDbException &) {
            failCheckout(transaction, callback, drogon::k503ServiceUnavailable,
                         "Order items could not be saved.");
        },
        receipt->orderId,
        userId);
}

void insertOrder(const std::shared_ptr<drogon::orm::Transaction> &transaction,
                 const std::shared_ptr<ResponseCallback> &callback,
                 const std::shared_ptr<CheckoutReceipt> &receipt,
                 const std::string &userId)
{
    transaction->execSqlAsync(
        "INSERT INTO orders (customer_id, total_amount, status) "
        "VALUES ($1, $2, 'pending') RETURNING id",
        [transaction, callback, receipt, userId](const drogon::orm::Result &result) {
            if (result.size() != 1)
            {
                failCheckout(transaction, callback, drogon::k503ServiceUnavailable,
                             "The order could not be created.");
                return;
            }
            receipt->orderId = std::to_string(result[0]["id"].as<long long>());
            saveOrderItems(transaction, callback, receipt, userId);
        },
        [transaction, callback](const drogon::orm::DrogonDbException &) {
            failCheckout(transaction, callback, drogon::k503ServiceUnavailable,
                         "The order could not be created.");
        },
        userId,
        receipt->totalAmount);
}

void validateCartAndCreateOrder(
    const std::shared_ptr<drogon::orm::Transaction> &transaction,
    const std::shared_ptr<ResponseCallback> &callback,
    const std::shared_ptr<CheckoutReceipt> &receipt,
    const std::string &userId)
{
    transaction->execSqlAsync(
        "SELECT p.id, p.seller_id, p.price::text AS unit_price, "
        "p.quantity AS available_quantity, ci.quantity "
        "FROM cart_items ci JOIN products p ON p.id = ci.product_id "
        "WHERE ci.user_id = $1 ORDER BY p.id FOR UPDATE OF ci, p",
        [transaction, callback, receipt, userId](const drogon::orm::Result &result) {
            if (result.size() == 0)
            {
                failCheckout(transaction, callback, drogon::k409Conflict,
                             "Your cart is empty.");
                return;
            }

            long long totalCents = 0;
            for (size_t index = 0; index < result.size(); ++index)
            {
                const auto &row = result[index];
                if (std::to_string(row["seller_id"].as<long long>()) == userId)
                {
                    failCheckout(transaction, callback, drogon::k409Conflict,
                                 "You cannot purchase your own product.");
                    return;
                }
                const int quantity = row["quantity"].as<int>();
                if (quantity > row["available_quantity"].as<int>())
                {
                    failCheckout(transaction, callback, drogon::k409Conflict,
                                 "A product in your cart no longer has enough stock.");
                    return;
                }

                long long unitPriceCents = 0;
                if (!moneyTextToCents(row["unit_price"].as<std::string>(), unitPriceCents) ||
                    unitPriceCents > (maximumOrderTotalCents - totalCents) / quantity)
                {
                    failCheckout(transaction, callback, drogon::k422UnprocessableEntity,
                                 "The order total is outside the supported range.");
                    return;
                }
                totalCents += unitPriceCents * quantity;
            }

            receipt->totalAmount = centsToMoneyText(totalCents);
            receipt->itemCount = result.size();
            insertOrder(transaction, callback, receipt, userId);
        },
        [transaction, callback](const drogon::orm::DrogonDbException &) {
            failCheckout(transaction, callback, drogon::k503ServiceUnavailable,
                         "The cart could not be checked for checkout.");
        },
        userId);
}

void checkout(const std::shared_ptr<drogon::orm::DbClient> &database,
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
    auto receipt = std::make_shared<CheckoutReceipt>();
    database->newTransactionAsync(
        [responder, receipt, userId](const std::shared_ptr<drogon::orm::Transaction> &transaction) {
            if (!transaction)
            {
                sendError(*responder, drogon::k503ServiceUnavailable,
                          "Checkout is temporarily unavailable.");
                return;
            }

            transaction->setCommitCallback([responder, receipt](bool committed) {
                if (!committed)
                {
                    sendError(*responder, drogon::k503ServiceUnavailable,
                              "The order could not be committed.");
                    return;
                }
                Json::Value body;
                body["order_id"] = receipt->orderId;
                body["total_amount"] = receipt->totalAmount;
                body["item_count"] = static_cast<Json::UInt64>(receipt->itemCount);
                body["status"] = "pending";
                auto response = drogon::HttpResponse::newHttpJsonResponse(body);
                response->setStatusCode(drogon::k201Created);
                (*responder)(response);
            });

            // Lock the customer's row so cart changes wait until checkout commits.
            transaction->execSqlAsync(
                "SELECT id FROM users WHERE id = $1 FOR UPDATE",
                [transaction, responder, receipt, userId](const drogon::orm::Result &result) {
                    if (result.size() == 0)
                    {
                        failCheckout(transaction, responder, drogon::k401Unauthorized,
                                     "Please log in again.");
                        return;
                    }
                    validateCartAndCreateOrder(transaction, responder, receipt, userId);
                },
                [transaction, responder](const drogon::orm::DrogonDbException &) {
                    failCheckout(transaction, responder, drogon::k503ServiceUnavailable,
                                 "Checkout could not start.");
                },
                userId);
        });
}

Json::Value formatOrderRows(const drogon::orm::Result &result)
{
    Json::Value orders(Json::arrayValue);
    long long currentOrderId = -1;
    Json::ArrayIndex currentIndex = 0;

    for (size_t index = 0; index < result.size(); ++index)
    {
        const auto &row = result[index];
        const auto orderId = row["order_id"].as<long long>();
        if (orderId != currentOrderId)
        {
            currentOrderId = orderId;
            Json::Value order;
            order["id"] = Json::Int64(orderId);
            order["total_amount"] = row["total_amount"].as<std::string>();
            order["status"] = row["status"].as<std::string>();
            order["created_at"] = row["created_at"].as<std::string>();
            order["items"] = Json::arrayValue;
            orders.append(std::move(order));
            currentIndex = orders.size() - 1;
        }

        const auto itemId = row["item_id"].as<std::string>();
        if (!itemId.empty())
        {
            Json::Value item;
            item["name"] = row["product_name"].as<std::string>();
            item["quantity"] = row["item_quantity"].as<int>();
            item["unit_price"] = row["unit_price"].as<std::string>();
            orders[currentIndex]["items"].append(std::move(item));
        }
    }
    return orders;
}

void listOrders(const std::shared_ptr<drogon::orm::DbClient> &database,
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
        "SELECT o.id AS order_id, o.total_amount::text AS total_amount, o.status, "
        "o.created_at::text AS created_at, COALESCE(oi.id::text, '') AS item_id, "
        "COALESCE(oi.product_name_snapshot, '') AS product_name, "
        "COALESCE(oi.quantity, 0) AS item_quantity, "
        "COALESCE(oi.unit_price::text, '') AS unit_price "
        "FROM orders o LEFT JOIN order_items oi ON oi.order_id = o.id "
        "WHERE o.customer_id = $1 ORDER BY o.created_at DESC, o.id DESC, oi.id",
        [responder](const drogon::orm::Result &result) {
            Json::Value body;
            body["orders"] = formatOrderRows(result);
            (*responder)(drogon::HttpResponse::newHttpJsonResponse(body));
        },
        [responder](const drogon::orm::DrogonDbException &) {
            sendError(*responder, drogon::k503ServiceUnavailable,
                      "Your orders could not be loaded right now.");
        },
        userId);
}

void getOrderDetails(const std::shared_ptr<drogon::orm::DbClient> &database,
                     const drogon::HttpRequestPtr &request,
                     ResponseCallback &&callback,
                     const std::string &rawOrderId)
{
    std::string userId;
    std::string orderId;
    if (!getUserId(request, userId))
    {
        sendError(callback, drogon::k401Unauthorized, "Please log in first.");
        return;
    }
    if (!parsePositiveId(rawOrderId, orderId))
    {
        sendError(callback, drogon::k400BadRequest, "Order ID must be positive.");
        return;
    }

    auto responder = std::make_shared<ResponseCallback>(std::move(callback));
    database->execSqlAsync(
        "SELECT o.id AS order_id, o.total_amount::text AS total_amount, o.status, "
        "o.created_at::text AS created_at, COALESCE(oi.id::text, '') AS item_id, "
        "COALESCE(oi.product_name_snapshot, '') AS product_name, "
        "COALESCE(oi.quantity, 0) AS item_quantity, "
        "COALESCE(oi.unit_price::text, '') AS unit_price "
        "FROM orders o LEFT JOIN order_items oi ON oi.order_id = o.id "
        "WHERE o.id = $1 AND o.customer_id = $2 "
        "ORDER BY oi.id",
        [responder](const drogon::orm::Result &result) {
            if (result.size() == 0)
            {
                sendError(*responder, drogon::k404NotFound, "Order was not found.");
                return;
            }
            Json::Value body;
            body["order"] = formatOrderRows(result)[0];
            (*responder)(drogon::HttpResponse::newHttpJsonResponse(body));
        },
        [responder](const drogon::orm::DrogonDbException &) {
            sendError(*responder, drogon::k503ServiceUnavailable,
                      "Order details could not be loaded right now.");
        },
        orderId,
        userId);
}
}  // namespace

void registerOrderRoutes(const std::shared_ptr<drogon::orm::DbClient> &database)
{
    drogon::app().registerHandler(
        "/api/orders",
        [database](const drogon::HttpRequestPtr &request, ResponseCallback &&callback) {
            checkout(database, request, std::move(callback));
        },
        {drogon::Post});

    drogon::app().registerHandler(
        "/api/orders",
        [database](const drogon::HttpRequestPtr &request, ResponseCallback &&callback) {
            listOrders(database, request, std::move(callback));
        },
        {drogon::Get});

    drogon::app().registerHandler(
        "/api/orders/{1}",
        [database](const drogon::HttpRequestPtr &request,
                   ResponseCallback &&callback,
                   const std::string &orderId) {
            getOrderDetails(database, request, std::move(callback), orderId);
        },
        {drogon::Get});
}