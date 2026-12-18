#pragma once

#include <drogon/drogon.h>

#include <memory>

void registerAuthRoutes(const std::shared_ptr<drogon::orm::DbClient> &database);