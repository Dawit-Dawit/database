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

if (!process.env.JWT_SECRET) {
  throw new Error("JWT_SECRET is missing. Add it to .env or Vercel environment variables.");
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
  try {
    await pool.query("SELECT 1");
    return res.json({ api: "ok", database: "connected" });
  } catch (error) {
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
    console.error(error);
  }
  if (res.headersSent) {
    return next(error);
  }
  return res.status(500).json({ error: "An unexpected server error occurred." });
});

module.exports = app;
