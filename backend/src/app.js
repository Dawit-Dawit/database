require("./env");
const path = require("path");
const express = require("express");
const cookieParser = require("cookie-parser");
const pool = require("./db");
const authRouter = require("./routes/auth");
const uploadsRouter = require("./routes/uploads");
const productsRouter = require("./routes/products");
const cartRouter = require("./routes/cart");
const ordersRouter = require("./routes/orders");

const missingEnvironment = [];
if (!process.env.DATABASE_URL) missingEnvironment.push("DATABASE_URL");
if (!process.env.JWT_SECRET) missingEnvironment.push("JWT_SECRET");
if (missingEnvironment.length > 0) {
  console.error("[Startup] Missing server configuration:", missingEnvironment);
}

const app = express();

app.disable("x-powered-by");
app.use(express.json({ limit: "1mb" }));
app.use(express.urlencoded({ extended: false, limit: "1mb" }));
app.use(cookieParser());

app.use("/api/auth", authRouter);
app.use("/api/uploads", uploadsRouter);
app.use("/api/products", productsRouter);
app.use("/api/cart", cartRouter);
app.use("/api/orders", ordersRouter);

app.get("/api/health", async (req, res) => {
  if (!process.env.DATABASE_URL) {
    return res.status(503).json({
      api: "ok",
      database: "unavailable",
      diagnostics: ["DATABASE_URL"]
    });
  }
  try {
    await pool.query("SELECT 1");
    return res.json({ api: "ok", database: "connected" });
  } catch (error) {
    console.error("[Health] Database check failed", {
      code: String(error?.code || "unknown")
    });
    return res.status(503).json({ api: "ok", database: "unavailable" });
  }
});

const frontendDirectory = path.join(__dirname, "..", "..", "frontend");
app.use(express.static(frontendDirectory));

app.use((req, res, next) => {
  if (req.path.startsWith("/api/")) {
    return res.status(404).json({ error: "API route not found." });
  }
  return res.sendFile(path.join(frontendDirectory, "index.html"));
});

app.use((error, req, res, next) => {
  if (process.env.NODE_ENV !== "production") {
    console.error("[Express] Request failed", {
      method: req.method,
      path: req.path,
      code: String(error?.code || "unknown"),
      message: String(error?.message || "Unknown error").slice(0, 300)
    });
  }
  if (res.headersSent) {
    return next(error);
  }
  return res.status(500).json({ error: "An unexpected server error occurred." });
});

module.exports = app;
