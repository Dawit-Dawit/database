const express = require("express");
const multer = require("multer");
const pool = require("../db");
const authenticate = require("../middleware/auth");
const cloudinaryService = require("../services/cloudinary");

const router = express.Router();

const allowedMimeTypes = new Set([
  "image/jpeg",
  "image/png",
  "image/gif",
  "image/webp"
]);

const upload = multer({
  storage: multer.memoryStorage(),
  limits: { fileSize: 5 * 1024 * 1024 },
  fileFilter(req, file, callback) {
    if (!allowedMimeTypes.has(file.mimetype)) {
      return callback(new multer.MulterError("LIMIT_UNEXPECTED_FILE", file.fieldname));
    }
    return callback(null, true);
  }
});

function detectImageMime(buffer) {
  if (buffer.length >= 3 &&
      buffer[0] === 0xff && buffer[1] === 0xd8 && buffer[2] === 0xff) {
    return "image/jpeg";
  }
  if (buffer.length >= 8 &&
      buffer.subarray(0, 8).equals(Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]))) {
    return "image/png";
  }
  if (buffer.length >= 6 &&
      ["GIF87a", "GIF89a"].includes(buffer.toString("ascii", 0, 6))) {
    return "image/gif";
  }
  if (buffer.length >= 12 &&
      buffer.toString("ascii", 0, 4) === "RIFF" &&
      buffer.toString("ascii", 8, 12) === "WEBP") {
    return "image/webp";
  }
  return null;
}

function validId(value) {
  return /^\d+$/.test(String(value));
}

function validateProduct(body) {
  const name = String(body.name || "").trim();
  const description = String(body.description || "").trim();
  const price = Number(body.price);
  const quantity = Number(body.quantity);

  if (!name || name.length > 200) {
    return { error: "Enter a product name up to 200 characters." };
  }
  if (!description) {
    return { error: "Enter a product description." };
  }
  if (description.length > 5000) {
    return { error: "Enter a product description up to 5000 characters." };
  }
  if (!Number.isFinite(price) || price <= 0 || price > 9999999999.99) {
    return { error: "Enter a valid product price." };
  }
  if (!Number.isInteger(quantity) || quantity < 0) {
    return { error: "Quantity must be a whole number that is zero or greater." };
  }

  const imageUrl = body.image_url == null ? null : String(body.image_url).trim();
  const imagePublicId = body.image_public_id == null
    ? null
    : String(body.image_public_id).trim();

  return {
    values: {
      name,
      description,
      price,
      quantity,
      imageUrl: imageUrl || null,
      imagePublicId: imagePublicId || null
    }
  };
}

async function removeFailedProductImage(publicId) {
  if (!publicId || !publicId.startsWith("marketplace/product/")) {
    return;
  }
  try {
    await cloudinaryService.deleteImage(publicId);
  } catch (error) {
    cloudinaryService.logError("product image cleanup", error);
  }
}

router.get("/", async (req, res, next) => {
  try {
    const search = String(req.query.search || "").trim();
    const limit = Math.min(Math.max(Number(req.query.limit) || 12, 1), 50);
    const offset = Math.max(Number(req.query.offset) || 0, 0);

    let result;
    if (search) {
      result = await pool.query(
        `SELECT p.id, p.seller_id, p.name, p.description, p.price,
                p.quantity, p.image_url, p.image_public_id,
                p.created_at, p.updated_at, u.full_name AS seller_name
         FROM products p
         JOIN users u ON u.id = p.seller_id
         WHERE p.quantity > 0
           AND (p.name ILIKE $1 OR p.description ILIKE $1)
         ORDER BY p.created_at DESC
         LIMIT $2 OFFSET $3`,
        [`%${search}%`, limit, offset]
      );
    } else {
      result = await pool.query(
        `SELECT p.id, p.seller_id, p.name, p.description, p.price,
                p.quantity, p.image_url, p.image_public_id,
                p.created_at, p.updated_at, u.full_name AS seller_name
         FROM products p
         JOIN users u ON u.id = p.seller_id
         WHERE p.quantity > 0
         ORDER BY p.created_at DESC
         LIMIT $1 OFFSET $2`,
        [limit, offset]
      );
    }

    return res.json({ products: result.rows });
  } catch (error) {
    console.error("[Products] Listing query failed", {
      code: String(error?.code || "unknown"),
      detail: String(error?.detail || "").slice(0, 300)
    });
    return next(error);
  }
});

router.get("/mine", authenticate, async (req, res, next) => {
  try {
    const result = await pool.query(
      `SELECT id, seller_id, name, description, price, quantity,
              image_url, image_public_id, created_at, updated_at
       FROM products
       WHERE seller_id = $1
       ORDER BY created_at DESC`,
      [req.user.id]
    );
    return res.json({ products: result.rows });
  } catch (error) {
    return next(error);
  }
});

router.get("/:id", async (req, res, next) => {
  try {
    if (!validId(req.params.id)) {
      return res.status(400).json({ error: "Invalid product ID." });
    }

    const result = await pool.query(
      `SELECT p.id, p.seller_id, p.name, p.description, p.price,
              p.quantity, p.image_url, p.image_public_id,
              p.created_at, p.updated_at, u.full_name AS seller_name
       FROM products p
       JOIN users u ON u.id = p.seller_id
       WHERE p.id = $1`,
      [req.params.id]
    );
    if (result.rows.length === 0) {
      return res.status(404).json({ error: "Product not found." });
    }
    return res.json({ product: result.rows[0] });
  } catch (error) {
    return next(error);
  }
});

router.post("/", authenticate, upload.single("image"), async (req, res, next) => {
  let uploadedPublicId = String(req.body.image_public_id || "");
  let uploadedImageUrl = String(req.body.image_url || "").trim();

  try {
    if (req.file) {
      if (!cloudinaryService.isConfigured()) {
        return res.status(503).json({
          error: "Cloudinary is not configured. Check the server-side image environment variables."
        });
      }
      if (detectImageMime(req.file.buffer) !== req.file.mimetype) {
        return res.status(415).json({
          error: "The image content does not match its file type. Use a valid JPEG, PNG, GIF, or WebP image."
        });
      }

      try {
        const result = await cloudinaryService.uploadImage(req.file.buffer, "product");
        uploadedImageUrl = result.secure_url;
        uploadedPublicId = result.public_id;
      } catch (error) {
        cloudinaryService.logError("product image upload", error);
        return res.status(502).json({
          error: cloudinaryService.publicUploadError(error)
        });
      }
    }

    req.body.image_url = uploadedImageUrl || null;
    req.body.image_public_id = uploadedPublicId || null;

    const validation = validateProduct(req.body);
    if (validation.error) {
      await removeFailedProductImage(uploadedPublicId);
      return res.status(400).json({ error: validation.error });
    }

    const values = validation.values;
    const result = await pool.query(
      `INSERT INTO products
       (seller_id, name, description, price, quantity, image_url, image_public_id)
       VALUES ($1, $2, $3, $4, $5, $6, $7)
       RETURNING id, seller_id, name, description, price, quantity,
                 image_url, image_public_id, created_at, updated_at`,
      [
        req.user.id,
        values.name,
        values.description,
        values.price,
        values.quantity,
        values.imageUrl,
        values.imagePublicId
      ]
    );
    return res.status(201).json({ product: result.rows[0] });
  } catch (error) {
    await removeFailedProductImage(uploadedPublicId);
    console.error("[Products] Product creation failed", {
      code: String(error?.code || "unknown"),
      detail: String(error?.detail || "").slice(0, 300)
    });
    return next(error);
  }
});

router.put("/:id", authenticate, async (req, res, next) => {
  try {
    if (!validId(req.params.id)) {
      return res.status(400).json({ error: "Invalid product ID." });
    }
    const validation = validateProduct(req.body);
    if (validation.error) {
      return res.status(400).json({ error: validation.error });
    }

    const values = validation.values;
    const result = await pool.query(
      `UPDATE products
       SET name = $1, description = $2, price = $3, quantity = $4,
           image_url = $5, image_public_id = $6, updated_at = CURRENT_TIMESTAMP
       WHERE id = $7 AND seller_id = $8
       RETURNING id, seller_id, name, description, price, quantity,
                 image_url, image_public_id, created_at, updated_at`,
      [
        values.name,
        values.description,
        values.price,
        values.quantity,
        values.imageUrl,
        values.imagePublicId,
        req.params.id,
        req.user.id
      ]
    );
    if (result.rows.length === 0) {
      return res.status(404).json({ error: "Product not found or you do not own it." });
    }
    return res.json({ product: result.rows[0] });
  } catch (error) {
    return next(error);
  }
});

router.delete("/:id", authenticate, async (req, res, next) => {
  try {
    if (!validId(req.params.id)) {
      return res.status(400).json({ error: "Invalid product ID." });
    }
    const result = await pool.query(
      `DELETE FROM products
       WHERE id = $1 AND seller_id = $2
       RETURNING id`,
      [req.params.id, req.user.id]
    );
    if (result.rows.length === 0) {
      return res.status(404).json({ error: "Product not found or you do not own it." });
    }
    return res.status(204).send();
  } catch (error) {
    return next(error);
  }
});

router.use((error, req, res, next) => {
  if (error instanceof multer.MulterError) {
    if (error.code === "LIMIT_FILE_SIZE") {
      return res.status(413).json({ error: "The image must be 5 MB or smaller." });
    }
    return res.status(400).json({
      error: "Only JPEG, PNG, GIF, and WebP images are allowed."
    });
  }
  return next(error);
});

module.exports = router;
