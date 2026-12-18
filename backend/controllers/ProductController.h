#pragma once

#include <drogon/drogon.h>

#include <memory>

void registerProductRoutes(const std::shared_ptr<drogon::orm::DbClient> &database);