const fs = require("fs");
const path = require("path");
const dotenv = require("dotenv");

const environmentKeys = [
  "DATABASE_URL",
  "CLOUDINARY_CLOUD_NAME",
  "CLOUDINARY_API_KEY",
  "CLOUDINARY_API_SECRET",
  "JWT_SECRET",
  "SESSION_SECRET",
  "NODE_ENV",
  "FRONTEND_URL"
];
const environmentFiles = [
  path.resolve(__dirname, "..", ".env"),
  path.resolve(__dirname, "..", "..", ".env")
];

for (const file of environmentFiles) {
  if (!fs.existsSync(file)) continue;
  const values = dotenv.parse(fs.readFileSync(file));
  for (const key of environmentKeys) {
    if (!process.env[key] && values[key]) {
      process.env[key] = values[key];
    }
  }
}

if (!process.env.JWT_SECRET && process.env.SESSION_SECRET) {
  process.env.JWT_SECRET = process.env.SESSION_SECRET;
}
