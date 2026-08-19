FROM python:3.13-slim
WORKDIR /app
COPY requirements.txt .
RUN pip install --no-cache-dir -r requirements.txt
COPY esphome_reticulum_gateway ./esphome_reticulum_gateway
COPY config ./config
ENTRYPOINT ["python", "-m", "esphome_reticulum_gateway.main"]
