#pragma once

#include <drogon/drogon.h>

#include <memory>

void registerImageUploadRoutes(const std::shared_ptr<drogon::orm::DbClient> &database);