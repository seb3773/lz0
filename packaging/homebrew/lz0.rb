class Lz0 < Formula
  desc "Asymmetric lossless compressor with tiny zero-allocation decoders"
  homepage "https://github.com/seb3773/lz0"
  url "https://github.com/seb3773/lz0/archive/refs/tags/v0.9.0.tar.gz"
  sha256 "bcec45ad805a5340241e3002f91a5ee5fc0bec3af23fc560be85b02044c74329"
  license "MIT"
  head "https://github.com/seb3773/lz0.git", branch: "main"

  depends_on "cmake" => :build

  def install
    system "cmake", "-S", ".", "-B", "build", *std_cmake_args
    system "cmake", "--build", "build"
    system "cmake", "--install", "build"
  end

  test do
    (testpath/"sample.txt").write("LZ0 Homebrew formula roundtrip check. " * 16)
    system bin/"lz0", "c", "-6", testpath/"sample.txt", testpath/"sample.lz0"
    system bin/"lz0dec", "-e", "min", testpath/"sample.lz0", testpath/"restored.txt"
    assert_equal (testpath/"sample.txt").read, (testpath/"restored.txt").read
    assert_match "0.9.0", shell_output("#{bin}/lz0dec -v")
  end
end

