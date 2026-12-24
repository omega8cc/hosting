<?php
/**
 * @file
 * Quota-relaled hooks for the Hosting site module.
 */

/**
 * Implements hook_hosting_quota_resource().
 */
function hosting_site_hosting_quota_resource() {
  $resources = array();

  $resources['sites'] = array(
    'title' => t('Sites'),
    'description' => t('The number of sites this client can have provisioned under them at any one time. Set to 0 for unlimited.'),
    'module' => 'hosting_site',
  );

  return $resources;
}

/**
 * Implements hook_hosting_quota_get_usage().
 */
function hosting_site_hosting_quota_get_usage($client, $resource, $start = NULL, $end = NULL) {
  if (hosting_get_client($client) && $resource == 'sites') {
    // A static copy counts in the disk space of its client and not as a site:
    // it has no PHP, no database and no cron.
    if (function_exists('hosting_static_platform_is_static')) {
      $sites = 0;
      $platforms = db_query("SELECT platform, COUNT(*) AS sites FROM {hosting_site} WHERE client = :client AND status <> :status GROUP BY platform", array(':client' => $client, ':status' => HOSTING_SITE_DELETED));
      foreach ($platforms as $platform) {
        if (!hosting_static_platform_is_static($platform->platform)) {
          $sites += $platform->sites;
        }
      }
      return $sites;
    }
    return db_query("SELECT count(*) FROM {hosting_site} WHERE client = :client AND status <> :status", array(':client' => $client, ':status' => HOSTING_SITE_DELETED))->fetchField();
  }
}

/**
 * Implements hook_hosting_quota_resource_render().
 */
function hosting_site_hosting_quota_resource_render($resource, $usage) {
  return t('@usage sites', array('@usage' => $usage));
}

/**
 * Check for quotas and return an appropriate error message to the site creation form.
 */
function hosting_site_quota_exceeded($node) {
  // The client as the site will have it: a nid or a title. Callers that give
  // the internal name still find theirs.
  $client = empty($node->client) ? FALSE : hosting_get_client($node->client);
  if (!$client && !empty($node->client)) {
    $client = hosting_get_client_by_uname($node->client);
  }
  if (!$client) {
    return FALSE;
  }
  $client = node_load($client->nid, NULL, TRUE);
  $under_quota = hosting_quota_check($client->nid, 'sites');
  $limit = $client->quota['sites']['limit'];
  if (!$under_quota && !empty($limit)) {
    return t('@client has reached their site quota of @sites. No new sites can be added unless an existing site is deleted or the site quota is increased.', array('@client' => $client->title, '@sites' => $limit));
  }
  return FALSE;
}
