// Builds the web UI into ./build (copied to ../data by extra_script.py on `pio run -t buildfs`).
// Only .gz files are shipped: ESPAsyncWebServer serves <file>.gz transparently.
//
//   npm run build                       production build
//   BOARD=http://<ip> npm start         dev server on :3000, API proxied to the board
const path = require("path");
const HtmlWebpackPlugin = require("html-webpack-plugin");
const MiniCssExtractPlugin = require("mini-css-extract-plugin");
const CompressionPlugin = require("compression-webpack-plugin");

const board = process.env.BOARD || "http://192.168.4.1";

module.exports = (env, argv) => {
  const production = argv.mode !== "development";
  return {
    mode: production ? "production" : "development",
    entry: "./src/js/index.js",
    devServer: {
      port: 3000,
      proxy: [{ context: ["/api"], target: board, changeOrigin: true }],
    },
    module: {
      rules: [
        {
          test: /\.m?js$/,
          exclude: /node_modules/,
          use: { loader: "babel-loader", options: { presets: ["@babel/preset-env"] } },
        },
        {
          test: /\.css$/i,
          use: [MiniCssExtractPlugin.loader, "css-loader", "postcss-loader"],
        },
      ],
    },
    plugins: [
      new HtmlWebpackPlugin({
        template: "./src/index.html",
        favicon: "./src/images/favicon.ico",
        inject: "body",
        minify: production,
      }),
      new MiniCssExtractPlugin({ filename: "style.css" }),
      ...(production ? [new CompressionPlugin({ test: /\.(js|css|html|ico)$/, deleteOriginalAssets: true, minRatio: Infinity })] : []),
    ],
    output: {
      filename: "bundle.js",
      chunkFilename: "[name].js", // lazily loaded parts (europe-map, mqtt)
      path: path.resolve(__dirname, "build"),
      clean: true,
    },
    performance: { hints: false },
    stats: "errors-warnings",
  };
};
