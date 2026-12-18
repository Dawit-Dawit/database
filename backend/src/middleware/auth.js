const jwt = require("jsonwebtoken");

function authenticate(req, res, next) {
  if (!process.env.JWT_SECRET) {
    return res.status(503).json({
      error: "Server authentication is not configured. Set JWT_SECRET in the deployment environment."
    });
  }

  const token = req.cookies?.auth_token;
  if (!token) {
    return res.status(401).json({ error: "Please log in first." });
  }

  try {
    const payload = jwt.verify(token, process.env.JWT_SECRET);
    req.user = {
      id: Number(payload.sub),
      email: payload.email
    };
    return next();
  } catch (error) {
    return res.status(401).json({ error: "Your login session is invalid or expired." });
  }
}

module.exports = authenticate;
