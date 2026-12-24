# The relay for a host that runs containers (render.yaml). 10000 is the port Render expects.
FROM alpine:3.22 AS build
RUN apk add --no-cache g++
COPY relay.cpp /
RUN g++ -O2 -std=c++20 -static /relay.cpp -o /ucmr-relay

FROM scratch
COPY --from=build /ucmr-relay /ucmr-relay
USER 65534
EXPOSE 10000
ENTRYPOINT ["/ucmr-relay", "--listen", "0.0.0.0:10000", "--visitor-header", "CF-Connecting-IP"]
