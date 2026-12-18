const express = require("express");
const pool = require("../db");
const authenticate = require("../middleware/auth");
const cloudinaryService = require("../services/cloudinary");

const router = express.Router();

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

router.post("/", authenticate, async (req, res, next) => {
  const uploadedPublicId = String(req.body.image_public_id || "");
  try {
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

module.exports = router;
