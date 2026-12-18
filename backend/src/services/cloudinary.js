require("../env");
const cloudinary = require("cloudinary").v2;

cloudinary.config({
  cloud_name: process.env.CLOUDINARY_CLOUD_NAME,
  api_key: process.env.CLOUDINARY_API_KEY,
  api_secret: process.env.CLOUDINARY_API_SECRET,
  secure: true
});

function isConfigured() {
  return Boolean(
    process.env.CLOUDINARY_CLOUD_NAME &&
    process.env.CLOUDINARY_API_KEY &&
    process.env.CLOUDINARY_API_SECRET
  );
}

async function getServerTimestamp() {
  const controller = new AbortController();
  const timeout = setTimeout(() => controller.abort(), 5000);

  try {
    // The unauthenticated root may return 403; its Date header is still authoritative.
    const response = await fetch("https://api.cloudinary.com", {
      method: "HEAD",
      signal: controller.signal
    });
    const serverDate = response.headers.get("date");
    const timestamp = Date.parse(serverDate);
    if (!serverDate || !Number.isFinite(timestamp)) {
      throw new Error("Cloudinary did not return a valid server date.");
    }
    return Math.floor(timestamp / 1000);
  } catch (error) {
    const timeError = new Error("Could not read Cloudinary server time.");
    timeError.code = "CLOUDINARY_TIME_SYNC";
    timeError.cause = error;
    throw timeError;
  } finally {
    clearTimeout(timeout);
  }
}

async function uploadImage(buffer, purpose) {
  const timestamp = await getServerTimestamp();
  return new Promise((resolve, reject) => {
    const stream = cloudinary.uploader.upload_stream(
      {
        folder: `marketplace/${purpose}`,
        resource_type: "image",
        overwrite: false,
        timestamp
      },
      (error, result) => {
        if (error) return reject(error);
        if (!result?.secure_url || !result?.public_id) {
          return reject(new Error("Cloudinary returned an incomplete upload result."));
        }
        return resolve(result);
      }
    );
    stream.end(buffer);
  });
}

async function deleteImage(publicId) {
  const timestamp = await getServerTimestamp();
  const params = { invalidate: true, public_id: publicId, timestamp };
  const signature = cloudinary.utils.api_sign_request(
    params,
    process.env.CLOUDINARY_API_SECRET
  );
  const form = new URLSearchParams({
    api_key: process.env.CLOUDINARY_API_KEY,
    invalidate: "true",
    public_id: publicId,
    signature,
    timestamp: String(timestamp)
  });

  const response = await fetch(
    `https://api.cloudinary.com/v1_1/${encodeURIComponent(process.env.CLOUDINARY_CLOUD_NAME)}/image/destroy`,
    {
      method: "POST",
      headers: { "content-type": "application/x-www-form-urlencoded" },
      body: form
    }
  );
  const result = await response.json();
  if (!response.ok || result.error) {
    const error = new Error(result.error?.message || "Cloudinary did not confirm image deletion.");
    error.http_code = response.status;
    throw error;
  }
  if (result.result !== "ok" && result.result !== "not found") {
    throw new Error("Cloudinary did not confirm image deletion.");
  }
  return result;
}

function logError(action, error) {
  const message = String(error?.message || "Unknown Cloudinary error.")
    .replace(/(api[_-]?secret|api[_-]?key)\s*[:=]\s*\S+/gi, "$1=[redacted]")
    .slice(0, 300);
  console.error(`[Cloudinary] ${action} failed`, {
    name: String(error?.name || "Error").slice(0, 80),
    httpCode: Number.isInteger(error?.http_code) ? error.http_code : undefined,
    message
  });
}

function publicUploadError(error) {
  if (error?.code === "CLOUDINARY_TIME_SYNC") {
    return "Could not verify Cloudinary's server time. Check your internet connection and retry.";
  }
  if (/stale request|timestamp/i.test(String(error?.message || ""))) {
    return "This computer's clock is out of sync with Cloudinary. Sync Windows date and time, then retry.";
  }
  if (error?.http_code === 401 || error?.http_code === 403) {
    return "Cloudinary rejected its server credentials. Check the Cloudinary settings in backend/.env.";
  }
  if (error?.http_code === 400) {
    return "Cloudinary could not process this image. Try a valid JPEG, PNG, GIF, or WEBP image under 5 MB.";
  }
  return "Cloudinary could not upload this image. Please try again.";
}

module.exports = {
  cloudinary,
  isConfigured,
  uploadImage,
  deleteImage,
  logError,
  publicUploadError
};
