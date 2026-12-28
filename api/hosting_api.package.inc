<?php
/**
 * @file
 * The packages of a site and of a platform through the panel interface, and the
 * comparison of a site with a platform it could go to.
 *
 * The panel knows them from the last Verify of each. Nothing here changes
 * anything.
 */

module_load_include('inc', 'hosting_api', 'hosting_api.list');

/**
 * GET sites/<nid>/packages: the modules, themes and profiles of a site, those
 * that are enabled first.
 */
function hosting_api_package_site($request) {
  return hosting_api_package_list(hosting_api_node($request['args'][0], 'site'), $request['query']);
}

/**
 * GET platforms/<nid>/packages: what is there for the sites of a platform.
 */
function hosting_api_package_platform($request) {
  return hosting_api_package_list(hosting_api_node($request['args'][0], 'platform'), $request['query']);
}

/**
 * The packages of a site or platform, as its page "Packages" lists them.
 */
function hosting_api_package_list($node, $sent) {
  // The permission of that page.
  if (!user_access('view package')) {
    hosting_api_refuse('not_allowed');
  }
  $site = $node->type === 'site';
  $query = db_select('hosting_package_instance', 'i');
  $query->join('node', 'n', 'n.nid = i.package_id');
  $query->join('hosting_package', 'p', 'p.vid = n.vid');
  // Its own rows: an install profile can carry the same number.
  $query->condition('i.rid', $node->nid)->condition('i.platform', hosting_package_node_rows_scope($node), 'IN');
  $text = hosting_api_search_text($sent);
  if ($text !== NULL) {
    // A person knows some by the title and some by the short name.
    $query->condition(db_or()->condition('n.title', hosting_api_like($text), 'LIKE')->condition('p.short_name', hosting_api_like($text), 'LIKE'));
  }
  $type = hosting_api_word($sent, 'type', array('module', 'theme', 'profile', 'platform'));
  if ($type !== NULL) {
    $query->condition('p.package_type', $type);
  }
  $state = hosting_api_word($sent, 'state', array('enabled', 'disabled'));
  if ($state !== NULL) {
    if (!$site) {
      hosting_api_refuse('bad_request', 'A platform has its packages for all sites, so none is enabled or disabled there.');
    }
    $query->condition('i.status', 0, $state === 'enabled' ? '<>' : '=');
  }
  $total = hosting_api_count($query);

  $query->addExpression('CASE WHEN i.status <> 0 THEN 1 ELSE 0 END', 'enabled');
  $query->fields('i', array('iid', 'package_id', 'version'))->fields('n', array('title'))->fields('p', array('short_name', 'package_type'));
  $limit = hosting_api_row_limit($sent);
  if (isset($sent['after'])) {
    $mark = array();
    if (!preg_match('/^([01])-([1-9][0-9]{0,9})-(.{0,255})$/Dsu', $sent['after'], $mark)) {
      hosting_api_refuse('bad_request', 'The field after takes the value of "next" from the answer before.');
    }
    // The order of the page: enabled first, then by title.
    $query->where('(CASE WHEN i.status <> 0 THEN 1 ELSE 0 END) < :on OR ((CASE WHEN i.status <> 0 THEN 1 ELSE 0 END) = :on AND (n.title > :title OR (n.title = :title AND i.iid > :iid)))', array(
      ':on' => (int) $mark[1],
      ':title' => $mark[3],
      ':iid' => (int) $mark[2],
    ));
  }
  $rows = $query->orderBy('enabled', 'DESC')->orderBy('n.title')->orderBy('i.iid')->range(0, $limit + 1)->execute()->fetchAll();
  $next = hosting_api_cut($rows, $limit);

  $used = $site ? array() : hosting_api_package_users($node->nid, $rows);
  $packages = array();
  foreach ($rows as $row) {
    $facts = array(
      'name' => hosting_api_text($row->short_name),
      'title' => hosting_api_text($row->title),
      'type' => $row->package_type,
      'release' => strlen((string) $row->version) ? hosting_api_text($row->version) : NULL,
    );
    if ($site) {
      $facts['enabled'] = (bool) $row->enabled;
    }
    else {
      // On how many of its sites it is enabled.
      $facts['sites'] = isset($used[$row->package_id]) ? (int) $used[$row->package_id] : 0;
    }
    $packages[] = $facts;
  }
  return array(
    $node->type => hosting_api_reference($node->nid),
    'packages' => $packages,
    'next' => $next ? $next->enabled . '-' . $next->iid . '-' . hosting_api_text($next->title) : NULL,
    'total' => $total,
  );
}

/**
 * On how many sites of a platform each of some packages is enabled, as its page
 * counts them.
 */
function hosting_api_package_users($platform, $rows) {
  $packages = array();
  foreach ($rows as $row) {
    $packages[] = $row->package_id;
  }
  if (!$packages) {
    return array();
  }
  return db_query('SELECT package_id, COUNT(iid) FROM {hosting_package_instance} WHERE platform = :platform AND status = 1 AND package_id IN (:packages) GROUP BY package_id', array(
    ':platform' => $platform,
    ':packages' => $packages,
  ))->fetchAllKeyed();
}

/**
 * GET sites/<nid>/options/migrate/<platform>: each package of a site beside the
 * same one of a platform it could go to.
 */
function hosting_api_package_compare($request) {
  $site = hosting_api_node($request['args'][0], 'site');
  $platform = node_load($request['args'][1]);
  $instance = $platform && $platform->type === 'platform' && module_exists('hosting_migrate') ? hosting_migrate_profile_instance($site, $platform->nid) : NULL;
  if (!$instance || !hosting_migrate_comparison_access($site, $instance->iid)) {
    // Who may take the site there need not see the page of the platform; to
    // whoever may do neither there is no such platform.
    hosting_api_node($request['args'][1], 'platform');
    if (!$instance) {
      hosting_api_refuse('not_found', 'This platform does not have the install profile of the site.');
    }
    hosting_api_refuse('not_allowed');
  }
  $words = array('same' => 'same', 'upgrade' => 'newer', 'missing' => 'missing', 'downgrade' => 'older');
  $packages = array();
  foreach (hosting_migrate_comparison_packages($site, $instance->iid) as $package) {
    $there = $package->target_version_code !== NULL;
    $packages[] = array(
      'name' => hosting_api_text($package->short_name),
      'here' => hosting_api_package_release($package->current_version),
      'there' => $there ? hosting_api_package_release($package->target_version) : NULL,
      // The panel calls an older one missing too.
      'is' => $package->status === 'missing' && $there ? 'older' : $words[$package->status],
      'enabled' => (bool) $package->enabled,
      // Its tables here are of a later version than the code there knows: the
      // site cannot go.
      'stops' => $package->status === 'downgrade' && $package->enabled,
    );
  }
  return array('site' => hosting_api_reference($site->nid), 'platform' => hosting_api_reference($platform->nid), 'packages' => $packages);
}

/**
 * A release as the panel shows it, or NULL where none is known.
 */
function hosting_api_package_release($version) {
  return $version === NULL || $version === '' || $version === '0' ? NULL : hosting_api_text($version);
}
