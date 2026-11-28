# Build context: repository root.
#   docker build -f backend/Dockerfile -t terravision-api .
#   docker build -f backend/Dockerfile --build-arg PRIMEUI_LICENSE=your-key -t terravision-api .
# The API serves the built Angular dispatch UI from wwwroot.

FROM node:22-alpine AS ui
ARG PRIMEUI_LICENSE=""
WORKDIR /ui
COPY web/dispatch-ui/package.json web/dispatch-ui/package-lock.json ./
RUN npm ci
COPY web/dispatch-ui ./
RUN npx ng build --define "PRIMEUI_LICENSE='${PRIMEUI_LICENSE}'"

FROM mcr.microsoft.com/dotnet/sdk:8.0 AS build
WORKDIR /src
COPY proto proto
COPY backend backend
RUN dotnet test backend/tests/Terravision.Tests/Terravision.Tests.csproj -c Release \
 && dotnet publish backend/src/Terravision.Api/Terravision.Api.csproj -c Release -o /app --no-self-contained

FROM mcr.microsoft.com/dotnet/aspnet:8.0
WORKDIR /app
COPY --from=build /app .
COPY --from=ui /ui/dist/dispatch-ui/browser ./wwwroot
RUN mkdir -p /app/data && chown app:app /app/data
ENV ASPNETCORE_URLS=http://+:8080
EXPOSE 8080
USER app
ENTRYPOINT ["dotnet", "Terravision.Api.dll"]
