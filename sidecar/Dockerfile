# syntax=docker/dockerfile:1
# Build context is the repository root (sidecar needs driver/d600_image.py):
#   docker build -f sidecar/Dockerfile .
FROM python:3.12-slim AS build
WORKDIR /build
COPY sidecar/requirements.txt .
RUN pip install --no-cache-dir --prefix=/install -r requirements.txt \
 && find /install -name '__pycache__' -type d -prune -exec rm -rf {} + \
 && find /install -name '*.dist-info' -type d -prune -exec rm -rf {} +

FROM python:3.12-slim
ENV PYTHONUNBUFFERED=1 PYTHONDONTWRITEBYTECODE=1 \
    D600_CONSUME_DIR=/consume D600_DATA_DIR=/data D600_PORT=8080
RUN useradd -r -u 10001 sidecar && mkdir -p /consume /data && chown sidecar /consume /data
COPY --from=build /install /usr/local
WORKDIR /app
COPY sidecar/ /app/sidecar/
COPY driver/d600_image.py /app/driver/d600_image.py
RUN rm -rf /app/sidecar/tests /app/sidecar/Dockerfile /app/sidecar/docker-compose.yml
USER sidecar
EXPOSE 8080
HEALTHCHECK --interval=30s --timeout=5s --retries=3 \
  CMD python -c "import urllib.request;urllib.request.urlopen('http://127.0.0.1:8080/health',timeout=4)"
CMD ["python", "-m", "sidecar.server"]
