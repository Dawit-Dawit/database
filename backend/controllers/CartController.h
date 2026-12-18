#pragma once

#include <drogon/drogon.h>

#include <memory>

void registerCartRoutes(const std::shared_ptr<drogon::orm::DbClient> &database);