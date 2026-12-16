// libFuzzer harness: one lavandula HTTP connection, replicating runServer()'s per-connection
// loop body (src/core/server.c) without the socket: parseRequest -> strip query -> findRoute /
// pathExists / 404 fallback -> requestContext -> jsonParse(body) -> global+route middleware via
// combineMiddleware/next (basic auth, a JSON validator) -> controller -> response header.
//
// State kept across inputs on purpose: the App (router, routes, credentials, middleware lists)
// is built once in LLVMFuzzerInitialize, as an application would before runServer(). Requests
// only read it; the only field the loop writes (app->middleware.current/finalHandler) is reset
// before each use exactly as server.c does. Validators are created per request.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lavandula.h"
#include "validator.h"

#define BUFFER_SIZE 4096   // server.c reads at most BUFFER_SIZE-1 bytes per request

static App app;

static HttpResponse homeController(RequestContext ctx) {
    (void)ctx;
    return ok("Hello, World!", TEXT_PLAIN);
}

static HttpResponse adminController(RequestContext ctx) {
    (void)ctx;
    return ok("admin", TEXT_PLAIN);
}

static HttpResponse jsonController(RequestContext ctx) {
    if (!ctx.hasBody || !ctx.body) return badRequest("no body", TEXT_PLAIN);
    char *name = jsonGetString(ctx.body, "name");
    int id = jsonGetInteger(ctx.body, "id");
    bool flag = jsonGetBool(ctx.body, "ok");
    JsonBuilder *inner = jsonGetJson(ctx.body, "data");
    if (inner) free(jsonStringify(inner));
    free(jsonStringify(ctx.body));
    if (name && id > 0 && flag) return created("created", APPLICATION_JSON);
    return ok("{}", APPLICATION_JSON);
}

static HttpResponse validatingMiddleware(RequestContext ctx, MiddlewareHandler *n) {
    JsonValidator v = createValidator();
    required(&v, "username");
    required(&v, "password");
    // validate() frees the rules array (not the strings) on success, so keep the strings first.
    char *owned[4];
    int ruleCount = v.ruleCount;
    for (int i = 0; i < ruleCount; i++) {
        owned[2 * i] = v.rules[i].field;
        owned[2 * i + 1] = v.rules[i].message;
    }
    bool valid = validate(&v, ctx.body);
    if (!valid) freeValidator(&v);
    for (int i = 0; i < 2 * ruleCount; i++) free(owned[i]);
    if (!valid) return badRequest("invalid", TEXT_PLAIN);
    return next(ctx, n);
}

static HttpResponse notFoundController(RequestContext ctx) {
    (void)ctx;
    return notFound("custom 404", TEXT_PLAIN);
}

// server.c's own fallback controllers (not declared in a public header).
HttpResponse defaultNotFoundController(RequestContext context);
HttpResponse defaultMethodNotAllowedController(RequestContext context);

int LLVMFuzzerInitialize(int *argc, char ***argv) {
    (void)argc; (void)argv;
    AppBuilder builder = createBuilder();
    useGlobalMiddleware(&builder, NULL);   // exercise the NULL-handler skip in next()
    app = build(builder);
    app.auth = initBasicAuth();
    addBasicCredentials(&app.auth, "admin", "password");

    get(&app, "/", homeController);
    post(&app, "/api/users", jsonController);
    put(&app, "/api/users", jsonController);
    get(&app, "/404", notFoundController);
    Route admin = get(&app, "/admin", adminController);
    useLocalMiddleware(&admin, basicAuth);
    Route login = post(&app, "/login", jsonController);
    useLocalMiddleware(&login, validatingMiddleware);
    useLocalMiddleware(&login, basicAuth);
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    char buffer[BUFFER_SIZE] = {0};
    if (size > BUFFER_SIZE - 1) size = BUFFER_SIZE - 1;   // same cap as server.c's read()
    memcpy(buffer, data, size);

    HttpParser parser = parseRequest(buffer);
    HttpRequest request = parser.request;

    char *pathOnly = strdup(request.resource);
    if (!pathOnly) abort();
    char *queryStart = strchr(pathOnly, '?');
    if (queryStart) *queryStart = '\0';

    Route *route = findRoute(app.server.router, request.method, pathOnly);
    bool routeOfAnyMethodExists = pathExists(app.server.router, pathOnly);
    if (!route && !routeOfAnyMethodExists) {
        Route *notFoundRoute = findRoute(app.server.router, request.method, "/404");
        if (notFoundRoute) route = notFoundRoute;
    }
    free(pathOnly);

    RequestContext context = requestContext(&app, request);
    context.hasBody = parser.isValid && request.bodyLength > 0;
    context.body = context.hasBody ? jsonParse(request.body) : NULL;

    HttpResponse response;
    if (route) {
        app.middleware.current = 0;
        MiddlewareHandler combined = combineMiddleware(&app.middleware, route->middleware);
        response = next(context, &combined);
        free(combined.handlers);
    } else {
        app.middleware.current = 0;
        app.middleware.finalHandler = routeOfAnyMethodExists ? defaultMethodNotAllowedController : defaultNotFoundController;
        response = next(context, &app.middleware);
    }

    freeJsonBuilder(context.body);

    const char *content = response.content ? response.content : "";
    char header[512];
    snprintf(header, sizeof(header),
             "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
             response.status, httpStatusCodeToStr(response.status),
             response.contentType ? response.contentType : "", (int)strlen(content));

    freeParser(&parser);
    return 0;
}
