cmake_minimum_required(VERSION 3.20)

project(marketplace_backend LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Drogon CONFIG REQUIRED)
find_package(unofficial-sodium CONFIG REQUIRED)
find_package(CURL REQUIRED)
find_package(OpenSSL REQUIRED)

add_executable(marketplace_backend
	main.cpp
	controllers/AuthController.cpp
	controllers/ImageController.cpp
	controllers/ProductController.cpp
	controllers/CartController.cpp
	controllers/OrderController.cpp
	services/CloudinaryService.cpp
	services/PasswordService.cpp
)
target_link_libraries(marketplace_backend PRIVATE
	Drogon::Drogon
	unofficial-sodium::sodium
	CURL::libcurl
	OpenSSL::Crypto
)