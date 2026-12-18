#pragma once

#include <drogon/drogon.h>

#include <memory>

void registerOrderRoutes(const std::shared_ptr<drogon::orm::DbClient> &database);