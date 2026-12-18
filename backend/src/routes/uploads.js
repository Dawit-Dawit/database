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
      return callback(new Error("Only JPEG, PNG, GIF, and WebP images are allowed."));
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

async function removeUploadedImage(publicId) {
  try {
    await cloudinaryService.deleteImage(publicId);
  } catch (error) {
    cloudinaryService.logError("uploaded image cleanup", error);
  }
}

function requireCloudinary(req, res, next) {
  if (!cloudinaryService.isConfigured()) {
    return res.status(503).json({
      error: "Cloudinary is not configured. Check the server-side Cloudinary environment variables."
    });
  }
  return next();
}

router.post(
  "/images",
  authenticate,
  requireCloudinary,
  upload.single("image"),
  async (req, res, next) => {
    try {
      if (!req.file) {
        return res.status(400).json({ error: "Choose an image to upload." });
      }

      const purpose = String(req.body.purpose || "");
      if (!["profile", "product"].includes(purpose)) {
        return res.status(400).json({ error: "Image purpose must be profile or product." });
      }

      if (detectImageMime(req.file.buffer) !== req.file.mimetype) {
        return res.status(415).json({
          error: "The image content does not match its file type. Use a valid JPEG, PNG, GIF, or WEBP image."
        });
      }

      let result;
      try {
        result = await cloudinaryService.uploadImage(req.file.buffer, purpose);
      } catch (error) {
        cloudinaryService.logError("image upload", error);
        return res.status(502).json({ error: cloudinaryService.publicUploadError(error) });
      }

      if (purpose === "profile") {
        try {
          const updated = await pool.query(
            `UPDATE users
             SET profile_image_url = $1, profile_image_public_id = $2
             WHERE id = $3`,
            [result.secure_url, result.public_id, req.user.id]
          );
          if (updated.rowCount === 0) {
            await removeUploadedImage(result.public_id);
            return res.status(404).json({ error: "The profile could not be found." });
          }
        } catch (error) {
          await removeUploadedImage(result.public_id);
          console.error("[Cloudinary] Profile image database update failed", {
            code: String(error.code || "unknown")
          });
          return res.status(503).json({
            error: "The image could not be saved to your profile. Please retry."
          });
        }
      }

      return res.status(201).json({
        image_url: result.secure_url,
        image_public_id: result.public_id
      });
    } catch (error) {
      return next(error);
    }
  }
);

router.use((error, req, res, next) => {
  if (error instanceof multer.MulterError) {
    if (error.code === "LIMIT_FILE_SIZE") {
      return res.status(413).json({ error: "The image must be 5 MB or smaller." });
    }
  }
  if (error.message === "Only JPEG, PNG, GIF, and WebP images are allowed.") {
    return res.status(415).json({ error: error.message });
  }
  return next(error);
});

module.exports = router;
