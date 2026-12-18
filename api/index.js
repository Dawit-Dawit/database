let app;

try {
  app = require("../backend/src/app");
} catch (error) {
  console.error("[Startup] Express application failed to initialize", {
    name: String(error?.name || "Error").slice(0, 80),
    code: String(error?.code || "unknown"),
    message: String(error?.message || "Unknown startup error").slice(0, 300)
  });

  const express = require("express");
  app = express();
  app.get("/api/health", (req, res) => {
    res.status(503).json({
      api: "unavailable",
      database: "unknown",
      error: "The server application failed to initialize."
    });
  });
  app.use((req, res) => {
    res.status(503).json({
      error: "The server application failed to initialize."
    });
  });
}

module.exports = app;
