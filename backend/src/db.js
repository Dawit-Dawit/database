require("./env");
const { Pool } = require("pg");

function missingDatabaseError() {
  const error = new Error("DATABASE_URL is missing. Configure it in Vercel or backend/.env.");
  error.code = "DATABASE_NOT_CONFIGURED";
  return error;
}

const databaseUrl = process.env.DATABASE_URL;
let pool = null;

if (databaseUrl) {
  let connectionString = databaseUrl;
  if (connectionString.includes("sslmode=require") &&
      !connectionString.includes("uselibpqcompat=")) {
    connectionString += connectionString.includes("?") ? "&" : "?";
    connectionString += "uselibpqcompat=true";
  }

  pool = new Pool({
    connectionString,
    max: 5,
    idleTimeoutMillis: 30000,
    connectionTimeoutMillis: 10000
  });

  pool.on("error", (error) => {
    console.error("[Database] Unexpected PostgreSQL pool error", {
      code: String(error?.code || "unknown"),
      message: String(error?.message || "Unknown database error").slice(0, 300)
    });
  });
} else {
  console.error("[Startup] DATABASE_URL is not configured.");
  pool = {
    async query() {
      throw missingDatabaseError();
    },
    async connect() {
      throw missingDatabaseError();
    }
  };
}

module.exports = pool;
