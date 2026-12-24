<?php
/**
 * @file
 * API for mapping packages to various Hosting node types
 */

/**
 * Merge the package lists of one kind that a sync is given.
 *
 * The later list wins a name found in more than one. From Drupal 8 on the
 * backend tags each copy it found with its origin, Drupal's own order of
 * precedence (core 0, an install profile 1, sites/all 2, the root directory
 * 3): when every copy carries one, a name keeps the copy of the highest
 * origin, the one Drupal runs, so a profile's or a sites/all copy no longer
 * beats the root directory's. Lists without the tag (Drupal 7, whose order
 * the plain merge already follows, or an older backend) merge as before.
 *
 * @param array $args
 *   The package lists the sync was given, each keyed by kind.
 * @param string $plural
 *   The kind: modules, themes, profiles, platforms.
 *
 * @return array
 *   The merged packages, keyed by name.
 */
function _hosting_package_merge_lists($args, $plural) {
  $lists = array();
  $tagged = TRUE;
  foreach ($args as $arg) {
    if (is_array($arg) && array_key_exists($plural, $arg) && is_array($arg[$plural])) {
      $lists[] = $arg[$plural];
      foreach ($arg[$plural] as $package) {
        if (!is_array($package) || !isset($package['origin']) || !is_numeric($package['origin'])) {
          $tagged = FALSE;
        }
      }
    }
  }
  $merged = array();
  foreach ($lists as $list) {
    if (!$tagged) {
      $merged = array_merge($merged, $list);
      continue;
    }
    foreach ($list as $name => $package) {
      if (isset($merged[$name]) && (int) $merged[$name]['origin'] > (int) $package['origin']) {
        continue;
      }
      $merged[$name] = $package;
    }
  }
  return $merged;
}

/**
 * Generate instances to reference nodes to releases.
 *
 * This function uses extensible parameters, so you
 * can pass multiple groups of packages to reference
 * to the node.
 *
 * This mimics Drupal's module and theme override
 * functionality, in that only the top most item
 * will be referenced to the node.
 *
 * @param $rid
 *   The nid of the entity on which we are operating.
 * @param $type
 *   The type of the entity on which we are operating (platform, site or
 *   profile.
 */
function hosting_package_instance_sync($rid, $type) {
  $map = _hosting_package_plural_map();
  // phpcs:ignore PHPCompatibility.FunctionUse.ArgumentFunctionsReportCurrentValue.NeedsInspection
  $args = func_get_args();

  $rid = array_shift($args);
  // We need to pass in $type, since there's a possibility of collision b/w a
  // profile's iid, and the nid of a site or platform.
  $type = array_shift($args);

  // Figure out the platform nid
  $platform = 0;
  if ($type == 'platform') {
    $platform = $rid;
  }
  elseif ($type == 'site') {
    $node = node_load($rid);
    $platform = $node->platform;
  }
  elseif ($type == 'profile') {
    $sql = 'SELECT rid
            FROM {hosting_package_instance}
            WHERE iid = :rid';
    $platform = db_query($sql, array(':rid' => $rid))->fetchField();
  }
  else {
    watchdog('hosting_package', 'Unrecognized entity type (' . $type . ') passed to hosting_package_instance_sync().', array(), WATCHDOG_WARNING);
  }

  // Mark every instance of this entity; the ones the sync does not see
  // again are removed at the end. A profile's instances are keyed by the
  // profile instance's own iid, which can equal the nid of a site or a
  // platform, so every sync stays within its own platform: a platform's and
  // a profile's rows name the platform, a site's rows name the site's
  // platform or -1 for site-specific packages; rows written before the
  // platform column existed carry 0.
  $scope = NULL;
  if ($platform) {
    $scope = ($type == 'site') ? array(0, -1, $platform) : array(0, $platform);
  }
  $mark = db_update('hosting_package_instance')
    ->fields(array(
      'status' => -1, // @todo remove magic number?
    ))
    ->condition('rid', $rid);
  if ($scope) {
    $mark->condition('platform', $scope, 'IN');
  }
  $mark->execute();

  foreach ($map as $plural => $key) {
    $merged = _hosting_package_merge_lists($args, $plural);

    foreach ($merged as $name => $package) {
      $conditions = array(
        'i.rid' => $rid,
        'i.package_id' => $package['package_id'],
      );
      if ($scope) {
        $conditions['i.platform'] = $scope;
      }
      $instance = hosting_package_instance_load($conditions);
      if (!$instance) {
        $instance = new stdClass();
        $instance->rid = $rid;
        $instance->package_id = $package['package_id'];
      }
      $instance->languages = isset($package['info']['languages']) ? $package['info']['languages'] : array();
      $instance->filename = isset($package['filename']) ? $package['filename'] : '';
      $instance->version = isset($package['version']) ? $package['version'] : 'Unknown';
      $instance->schema_version = isset($package['schema_version']) ? $package['schema_version'] : 0;
      $instance->version_code = hosting_package_instance_version_code($instance->version);
      $instance->status = array_key_exists('status', $package) ? $package['status'] : 0;
      $instance->platform = isset($package['platform']) ? $package['platform'] : $platform;

      hosting_package_instance_save($instance);
    }
  }

  // Whatever is still marked is gone from the codebase. A platform's stale
  // rows include its vanished profile instances, and a profile's packages
  // are keyed by that instance's iid: nothing would ever look those rows up
  // again, and they were the bulk of a long-lived master's instance table.
  $stale = db_select('hosting_package_instance', 'i')
    ->fields('i', array('iid'))
    ->condition('rid', $rid)
    ->condition('status', -1); // @todo remove magic number?
  if ($scope) {
    $stale->condition('platform', $scope, 'IN');
  }
  $stale = $stale->execute()->fetchCol();
  if (!empty($stale)) {
    if ($type == 'platform') {
      hosting_package_instances_delete(hosting_package_instance_children($stale, $platform));
    }
    hosting_package_instances_delete($stale);
  }

  // A site's rows recorded on a platform it has since left: its own sync
  // stays within the current platform and never sees them again, and every
  // later Migrate comparison would count them beside the current ones. Rows
  // on the platform of a profile instance whose iid equals this site's nid
  // are that profile's packages and stay.
  if ($type == 'site' && $platform > 0) {
    $left = db_query("SELECT i.iid
                      FROM {hosting_package_instance} i
                      WHERE i.rid = :rid AND i.platform > 0 AND i.platform <> :platform
                      AND i.platform NOT IN (SELECT pi.rid
                                             FROM {hosting_package_instance} pi
                                             INNER JOIN {hosting_package} pp ON pp.nid = pi.package_id
                                             WHERE pi.iid = :iid AND pp.package_type = 'profile')",
                      array(':rid' => $rid, ':platform' => $platform, ':iid' => $rid))->fetchCol();
    if (!empty($left)) {
      hosting_package_instances_delete($left);
    }
  }
}

/**
 * Delete package instances together with their language rows.
 *
 * @param array $iids
 *   Instance ids.
 *
 * @return int
 *   The number of instances deleted.
 */
function hosting_package_instances_delete($iids) {
  $iids = array_values(array_unique(array_filter(array_map('intval', (array) $iids))));
  if (empty($iids)) {
    return 0;
  }
  foreach (array_chunk($iids, 500) as $chunk) {
    db_delete('hosting_package_languages')
      ->condition('iid', $chunk, 'IN')
      ->execute();
    db_delete('hosting_package_instance')
      ->condition('iid', $chunk, 'IN')
      ->execute();
  }
  // Clear the static cache for languages of package instances.
  _hosting_package_instances_load_languages(NULL, TRUE);
  return count($iids);
}

/**
 * The instances keyed by the given profile instances.
 *
 * A profile's packages are recorded with rid = the profile instance's iid.
 * An iid can equal a node nid, so only rows that name the same platform (or
 * none, for rows older than the platform column) and whose rid is not a
 * site or platform nid count: those are the only nodes that own rows here.
 *
 * @param array $iids
 *   Profile instance ids.
 * @param int $platform
 *   The platform nid the profiles belong to.
 *
 * @return array
 *   Instance ids.
 */
function hosting_package_instance_children($iids, $platform) {
  $iids = array_values(array_unique(array_filter(array_map('intval', (array) $iids))));
  $platform = (int) $platform;
  if (empty($iids) || $platform <= 0) {
    return array();
  }
  return db_query("SELECT i.iid
                   FROM {hosting_package_instance} i
                   LEFT JOIN {node} n ON n.nid = i.rid AND n.type IN ('site', 'platform')
                   WHERE i.rid IN (:iids) AND i.platform IN (:platforms) AND n.nid IS NULL",
                   array(':iids' => $iids, ':platforms' => array(0, $platform)))->fetchCol();
}

/**
 * Delete every package instance recorded for a platform.
 *
 * Covers the platform's own rows and the profile children keyed by its
 * profile instances' iids. A live site's rows are never touched: a platform
 * cannot be deleted while it carries sites, and the guard costs nothing.
 *
 * @param int $platform
 *   The platform nid.
 *
 * @return int
 *   The number of instances deleted.
 */
function hosting_package_instances_delete_by_platform($platform) {
  $platform = (int) $platform;
  if ($platform <= 0) {
    return 0;
  }
  $iids = db_query("SELECT i.iid
                    FROM {hosting_package_instance} i
                    WHERE i.platform = :platform
                    AND i.rid NOT IN (SELECT s.nid FROM {hosting_site} s INNER JOIN {node} n ON n.vid = s.vid WHERE s.status <> :deleted)",
                    array(':platform' => $platform, ':deleted' => _hosting_package_deleted_status('site')))->fetchCol();
  return hosting_package_instances_delete($iids);
}

/**
 * Whether any package instance belongs to no live platform or site.
 */
function hosting_package_instances_gc_pending() {
  return (bool) db_query_range(_hosting_package_instances_gc_select('1'), 0, 1, _hosting_package_instances_gc_args())->fetchField();
}

/**
 * Collect package instances that belong to no live platform or site.
 *
 * The rows of a deleted platform used to survive it: its profile children
 * were keyed by instance iids nobody looked up again, and a long-lived
 * master carried hundreds of thousands of them. Site-specific packages
 * (platform -1) and rows written before the platform column existed (0)
 * are left alone; a live site's rows are never touched. Bounded so a queue
 * run never holds the table.
 *
 * @param int $limit
 *   The most instances to delete in one call.
 *
 * @return int
 *   The number of instances deleted.
 */
function hosting_package_instances_gc($limit = 2000) {
  $limit = max(1, (int) $limit);
  $iids = db_query_range(_hosting_package_instances_gc_select('i.iid'), 0, $limit, _hosting_package_instances_gc_args())->fetchCol();
  $deleted = hosting_package_instances_delete($iids);

  // Language rows whose instance is gone.
  $orphans = db_query_range("SELECT DISTINCT l.iid
                             FROM {hosting_package_languages} l
                             LEFT JOIN {hosting_package_instance} i ON i.iid = l.iid
                             WHERE i.iid IS NULL", 0, $limit)->fetchCol();
  if (!empty($orphans)) {
    db_delete('hosting_package_languages')
      ->condition('iid', $orphans, 'IN')
      ->execute();
  }
  return $deleted;
}

/**
 * The SELECT of the leftover instances; see hosting_package_instances_gc().
 */
function _hosting_package_instances_gc_select($fields) {
  return "SELECT " . $fields . "
          FROM {hosting_package_instance} i
          WHERE i.platform > 0
          AND i.platform NOT IN (SELECT p.nid FROM {hosting_platform} p INNER JOIN {node} n ON n.vid = p.vid WHERE p.status <> :pdeleted)
          AND i.rid NOT IN (SELECT s.nid FROM {hosting_site} s INNER JOIN {node} m ON m.vid = s.vid WHERE s.status <> :sdeleted)";
}

/**
 * The arguments of _hosting_package_instances_gc_select().
 */
function _hosting_package_instances_gc_args() {
  return array(
    ':pdeleted' => _hosting_package_deleted_status('platform'),
    ':sdeleted' => _hosting_package_deleted_status('site'),
  );
}

/**
 * The status value that marks a deleted site or platform.
 *
 * The constants live in the site and platform modules, which may not be
 * loaded when this include runs on its own.
 */
function _hosting_package_deleted_status($type) {
  if ($type == 'platform' && defined('HOSTING_PLATFORM_DELETED')) {
    return HOSTING_PLATFORM_DELETED;
  }
  if ($type == 'site' && defined('HOSTING_SITE_DELETED')) {
    return HOSTING_SITE_DELETED;
  }
  return -2;
}

function _hosting_package_instance_languages($instance) {
  if (isset($instance->languages) && count($instance->languages)) {
    db_delete('hosting_package_languages')
      ->condition('iid', $instance->iid)
      ->execute();
    foreach ($instance->languages as $language) {
      $id = db_insert('hosting_package_languages')
        ->fields(array(
          'iid' => $instance->iid,
          'language' => $language,
        ))
        ->execute();
    }
  }

  // Clear the static cache for languages of package instances.
  _hosting_package_instances_load_languages(NULL, TRUE);
}

/**
 * @todo Please document this function.
 * @see http://drupal.org/node/1354
 */
function hosting_package_instance_update(&$instance) {
  $id = db_update('hosting_package_instance')
    ->fields(array(
      'rid' => $instance->rid,
      'package_id' => $instance->package_id,
      'filename' => $instance->filename,
      'schema_version' => $instance->schema_version,
      'version' => $instance->version,
      'version_code' => $instance->version_code,
      'status' => $instance->status,
      'platform' => $instance->platform
    ))
    ->condition('iid', $instance->iid)
    ->execute();

  _hosting_package_instance_languages($instance);
}

/**
 * @todo Please document this function.
 * @see http://drupal.org/node/1354
 */
function hosting_package_instance_create(&$instance) {
  $id = db_insert('hosting_package_instance')
    ->fields(array(
      'rid' => $instance->rid,
      'package_id' => $instance->package_id,
      'filename' => $instance->filename,
      'schema_version' => $instance->schema_version,
      'version' => $instance->version,
      'version_code' => $instance->version_code,
      'status' => $instance->status,
      'platform' => $instance->platform
    ))
    ->execute();
  $instance->iid = $id;
  _hosting_package_instance_languages($instance);
}

/**
 * Get the first package instance object that maches given parameters.
 *
 * @see hosting_package_instances_load()
 */
function hosting_package_instance_load($param) {
  return _hosting_package_instances_load($param);
}

/**
 * Get an array of all package instance objects that match given parameters.
 *
 * @param mixed $param
 *   If $param is an integer it will be matched against an instance iid. If
 *   $param is an array then the key/value pairs will be used as a WHERE clause
 *   in the form "WHERE key0 = value0 AND ... AND keyN = valueN". Both the keys
 *   and values of the $param array must be strings.
 *
 * @return mixed
 *   Returns an array of instance objects keyed by the instance iid. If there
 *   are no matches an empty array will be returned. If there was an error FALSE
 *   will be returned.
 */
function hosting_package_instances_load($param) {
  return _hosting_package_instances_load($param, TRUE);
}

/**
 * Internal function for hosting_package_instance(s)_load.
 */
function _hosting_package_instances_load($param, $multiple = FALSE) {
  $instances = array();
  $languages = TRUE;

  $query = db_select('hosting_package_instance', 'i')
    ->addTag('hosting_package_instances_load')
    ->fields('i', array('iid', 'version', 'version_code', 'schema_version', 'status', 'rid', 'package_id'));
  $package_alias = $query->leftJoin('hosting_package', 'p', 'i.package_id = %alias.nid');
  $query->fields($package_alias, array('package_type', 'nid', 'description', 'short_name', 'old_short_name'));
  $node_package_alias = $query->leftJoin('node', 'n', $package_alias . '.nid = %alias.nid');
  $query->fields($node_package_alias, array('title'));
  $node_instance_alias = $query->leftJoin('node', 'r', 'i.rid = %alias.nid');
  $query->fields($node_instance_alias, array('type'));
  $platform_alias = $query->leftJoin('hosting_platform', 'h', $node_instance_alias . '.nid = %alias.nid');

  if (is_numeric($param)) {
    $query->condition('i.iid', $param);
  }
  elseif (is_array($param)) {
    // 'platform_own': only rows of a platform's own, the instance rows of a
    // load over platforms. A profile's packages are recorded under its
    // instance's iid, which can equal another platform's nid, on the platform
    // that holds the profile: such a row has a platform of another number.
    if (!empty($param['platform_own'])) {
      $query->where('(i.platform = 0 OR i.platform = i.rid)');
    }
    unset($param['platform_own']);
    // 'languages' => FALSE: for a caller that has no use for them, one query
    // less for each instance.
    $languages = !isset($param['languages']) || $param['languages'];
    unset($param['languages']);
    // Turn the conditions into a query.
    foreach ($param as $key => $value) {
      $query->condition($key, $value);
    }
  }
  else {
    return FALSE;
  }

  $result = $query->execute();

  foreach ($result as $instance) {
    if ($languages) {
      $instance->languages = _hosting_package_instances_load_languages($instance->iid);
    }
    if (!$multiple) {
      return $instance;
    }
    $instances[$instance->iid] = $instance;
  }
  return $instances;
}

/**
 * Get the languages associated with an instance of a package.
 */
function _hosting_package_instances_load_languages($instance_id = NULL, $reset = FALSE) {
  static $instances = array();
  if (!empty($reset)) {
    $instances = array();
  }

  // Build the array of languages if requested and we need to.
  if (!is_null($instance_id) && !isset($instances[$instance_id])) {
    $languages = array('en' => 'en');

    // load language options: if argument is null, load all language options
    $lang_result = db_query("SELECT DISTINCT(language) FROM {hosting_package_languages} WHERE iid = :iid", array(':iid' => $instance_id));
    while ($language = $lang_result->fetch()) {
      $languages[$language->language] = _hosting_language_name($language->language);
    }

    $instances[$instance_id] = $languages;
  }

  // Return the array of languages if requested.
  return !is_null($instance_id) ? $instances[$instance_id] : NULL;

}


/**
 * @todo Please document this function.
 * @see http://drupal.org/node/1354
 */
function hosting_package_instance_save(&$instance) {
  if (!isset($instance->iid)) {
    hosting_package_instance_create($instance);
  }
  else {
    hosting_package_instance_update($instance);
  }
}

/**
 * @todo Please document this function.
 * @see http://drupal.org/node/1354
 */
function hosting_package_instance_delete($instance) {
  db_delete('hosting_package_languages')
    ->condition('iid', $instance->iid)
    ->execute();
  db_delete('hosting_package_instance')
    ->condition('iid', $instance->iid)
    ->execute();
}

/**
 * Turn package version string into a number
 *
 * This function returns a float value for the number that represents the
 * version string.
 */
function hosting_package_instance_version_code($version) {

  $defaults = array(
    'platform_major' => 0,
    'platform_minor' => 0,
    'package_major' => 0,
    'package_minor' => 0,
    'package_version_type' => 'release',
    'package_patch_level' => 0,
  );

  $release_types = array(
    '' => 0,
    'dev' => 0,
    'unstable' => 1,
    'alpha' => 2,
    'beta' => 3,
    'rc' => 4,
    'release' => 5,
  );

  $regex = array(
    'core' => '/^(?P<platform_major>\d?)\.(?P<platform_minor>[x\d]*)?(-(?P<package_version_type>dev|unstable|alpha|beta|rc)?(?P<package_patch_level>\d)*)?$/',
    // Three numbers, as Drupal 8+ core (11.4.11), Backdrop core (1.35.2) and
    // semantic contrib releases (6.19.3, 2.1.0-beta1) are numbered: the
    // contrib pattern below, unanchored, read 11.4.11 as 1.4 and 6.19.3 as
    // 6.19, so 9.5 sorted above 11.4 and a patch release equal to the last.
    'semver' => '/^(?P<platform_major>\d+)\.(?P<platform_minor>\d+)\.(?P<package_major>\d+)(-(?P<package_version_type>alpha|unstable|beta|rc|dev)(?P<package_patch_level>\d*))?$/',
    // A Drupal 8+ contrib release numbered 8.x-A.B is the semantic A.B.0
    // Drupal.org's own versioning maps it to: read it there, so a project's
    // move from one scheme to the other (8.x-3.10 to 3.11.0 or 4.0.0) reads
    // as the upgrade it is. A Drupal 7 release then compares above it, which
    // no Migrate between a Drupal 7 and a Drupal 8+ platform could act on.
    'drupal8' => '/^8\.x-(?P<platform_major>\d+)\.(?P<platform_minor>\d+|x)(-(?P<package_version_type>alpha|unstable|beta|rc|dev)(?P<package_patch_level>\d*))?$/',
    // A Backdrop contrib release (1.x-6.19.3, 1.x-1.5, 1.x-6.20.0-beta1, 1.x-2.x-dev):
    // its two or three numbers in order, then a pre-release, which the
    // prefixed pattern below has no room for.
    'backdrop' => '/^(?P<platform_major>1)\.x-(?P<platform_minor>\d+)\.(?P<package_major>\d+|x)(\.(?P<package_minor>\d+))?(-(?P<package_version_type>alpha|unstable|beta|rc|dev)(?P<package_patch_level>\d*))?$/',
    // A core-prefixed release with three numbers for any other core: the
    // third goes where a pre-release number would.
    'prefixed' => '/^(?P<platform_major>\d+)\.x-(?P<package_major>\d+)\.(?P<package_minor>\d+)\.(?P<package_patch_level>\d+)$/',
    'contrib' => "/(?P<platform_major>\d?)\.(?P<platform_minor>[x\d]*)?(-(?P<package_major>\d*)?\.(?P<package_minor>[x\d]*)?(-(?P<package_version_type>alpha|unstable|beta|rc|dev)?(?P<package_patch_level>[\d]*)?)?)?/",
  );

  // Build metadata after a plus sign carries no order (semantic versioning;
  // Drupal's own dev snapshots, 8.x-1.0+5-dev, read as their tag as before).
  $version = preg_replace('/\+.*$/', '', (string) $version);

  $matches = array();
  if (preg_match($regex['core'], $version, $matches)) {
    $matches = array_merge($defaults, $matches);
  }
  elseif (preg_match($regex['semver'], $version, $matches)) {
    $matches = array_merge($defaults, array_filter($matches, 'strlen'));
  }
  elseif (preg_match($regex['drupal8'], $version, $matches)) {
    $matches = array_merge($defaults, array_filter($matches, 'strlen'));
  }
  elseif (preg_match($regex['backdrop'], $version, $matches)) {
    $matches = array_merge($defaults, array_filter($matches, 'strlen'));
  }
  elseif (preg_match($regex['prefixed'], $version, $matches)) {
    $matches = array_merge($defaults, $matches);
  }
  elseif (preg_match($regex['contrib'], $version, $matches)) {
    $matches = array_merge($defaults, $matches);
  }
  else {
    return 0;
  }
  // we use the float type because php generally has a maximum integer value to small to handle this value
  $result =  (float) sprintf("%d%02d%02d%02d%02d%02d",
    $matches['platform_major'], $matches['platform_minor'], $matches['package_major'],
    $matches['package_minor'], $release_types[$matches['package_version_type']],
    $matches['package_patch_level']);

  return $result;
}

/**
 * Compares the packages of two entities: what moving one onto the other means.
 *
 * Each side is a site or platform nid, or a profile instance iid. A profile
 * instance's iid can equal a site's or a platform's nid, and its packages are
 * recorded under that iid: give each side's kind so that only its own rows are
 * read. Called without the kinds, the rows are read by number alone, as before.
 *
 * @param int $current
 *   The entity moved, usually a site nid.
 * @param int $target
 *   The entity it would move onto, usually a profile instance iid.
 * @param string $current_type
 *   'site', 'platform' or 'profile', or NULL.
 * @param string $target_type
 *   'site', 'platform' or 'profile', or NULL.
 *
 * @return array
 *   The counts 'error', 'missing', 'upgrade' and 'downgrade'. 'ambiguous' is 1
 *   when a side's rows cannot be told from another entity's, with
 *   'ambiguous_why' saying which (see hosting_package_ref_ambiguous()): the
 *   counts may then mix the two, and a caller that must not act on a guess
 *   refuses.
 */
function hosting_package_comparison($current, $target, $current_type = NULL, $target_type = NULL) {

  $current_table = _hosting_package_temporary_table($current, $current_type);
  $target_table = _hosting_package_temporary_table($target, $target_type);

  $status = array('ambiguous' => 0);
  $result = db_query("SELECT count(c.nid) AS error
                      FROM $current_table c
                      LEFT JOIN $target_table t
                      ON c.nid=t.nid
                      WHERE (t.schema_version > 0) && (c.schema_version > t.schema_version)
                      AND c.status = :cstatus",
                      array(
                        ':cstatus' => 1,
                        )
                      );

  foreach ($result as $obj) {
    $status['error'] = $obj->error;
  }

  $result = db_query("SELECT COUNT(c.nid) AS missing
                      FROM $current_table c
                      LEFT JOIN $target_table t
                      ON c.nid=t.nid
                      WHERE t.nid IS NULL
                      AND c.status = :c_status",
                      array(
                        ':c_status' => 1,
                        )
                      );
  foreach ($result as $obj) {
    $status['missing'] = $obj->missing;
  }

  $result = db_query("SELECT COUNT(c.nid) as upgrade
                      FROM $current_table c
                      LEFT JOIN $target_table t
                      ON c.nid=t.nid
                      WHERE ((c.version_code < t.version_code) OR (c.schema_version < t.schema_version))
                      AND c.status = :c_status",
                      array(
                        ':c_status' => 1,
                        )
                      );

  foreach ($result as $obj) {
    $status['upgrade'] = $obj->upgrade;
  }

  $result = db_query("SELECT count(c.nid) AS downgrade
                      FROM $current_table c
                      LEFT JOIN $target_table t
                      ON c.nid=t.nid
                      WHERE (c.version_code > t.version_code)");

  foreach ($result as $obj) {
    $status['downgrade'] = $obj->downgrade;
  }

  foreach (array(array($current, $current_type), array($target, $target_type)) as $side) {
    $why = ($side[1] === NULL) ? '' : hosting_package_ref_ambiguous($side[0], $side[1]);
    if ($why !== '' && empty($status['ambiguous'])) {
      $status['ambiguous'] = 1;
      $status['ambiguous_why'] = $why;
    }
  }

  return $status;
}

/**
 * The platform whose rows a sync of this entity writes, or 0 when unknown.
 *
 * A platform's and a profile's rows name the platform, a site's rows name the
 * site's platform (and -1 for site-specific packages), as
 * hosting_package_instance_sync() writes them.
 *
 * @param int $ref
 *   A site or platform nid, or a profile instance iid.
 * @param string $type
 *   'site', 'platform' or 'profile'.
 */
function hosting_package_ref_platform($ref, $type) {
  $ref = (int) $ref;
  if ($ref <= 0) {
    return 0;
  }
  if ($type == 'platform') {
    return $ref;
  }
  if ($type == 'site') {
    return (int) db_query("SELECT s.platform FROM {hosting_site} s INNER JOIN {node} n ON n.vid = s.vid WHERE n.nid = :nid AND n.type = 'site'", array(':nid' => $ref))->fetchField();
  }
  if ($type == 'profile') {
    return (int) db_query("SELECT rid FROM {hosting_package_instance} WHERE iid = :iid", array(':iid' => $ref))->fetchField();
  }
  return 0;
}

/**
 * Whether an entity's package rows cannot be told from another entity's.
 *
 * A profile's packages are recorded under its instance's iid, on the platform
 * that holds the instance; a site's or a platform's under its nid, on its own
 * platform. When the number and the platform are both the same, the two syncs
 * write the same rows and no read can separate them: a site on a platform one
 * of whose profile instances has the site's nid, a platform whose own profile
 * instance has the platform's nid.
 *
 * @param int $ref
 *   A site or platform nid, or a profile instance iid.
 * @param string $type
 *   'site', 'platform' or 'profile'.
 *
 * @return string
 *   Which records share this one's rows, as a clause, or '' when none do.
 */
function hosting_package_ref_ambiguous($ref, $type) {
  $ambiguous = &drupal_static(__FUNCTION__, array());
  $ref = (int) $ref;
  $key = $type . ':' . $ref;
  if (isset($ambiguous[$key])) {
    return $ambiguous[$key];
  }
  $platform = hosting_package_ref_platform($ref, $type);
  $other = '';
  // Rows recorded before the platform column carry 0 and are read by every
  // kind: under a number that is both a node's and a profile instance's, they
  // belong to either.
  $node = (int) db_query("SELECT nid FROM {node} WHERE nid = :nid AND type IN ('site', 'platform')", array(':nid' => $ref))->fetchField();
  $profile = (int) db_query("SELECT i.iid FROM {hosting_package_instance} i INNER JOIN {hosting_package} p ON p.nid = i.package_id WHERE i.iid = :iid AND p.package_type = 'profile'", array(':iid' => $ref))->fetchField();
  if ($node && $profile && db_query_range("SELECT 1 FROM {hosting_package_instance} WHERE rid = :rid AND platform = 0", 0, 1, array(':rid' => $ref))->fetchField()) {
    $other = $type . ' ' . $ref . ' and a profile instance share that number, and some of its rows were recorded before the panel noted their platform';
  }
  elseif ($platform > 0 && ($type == 'site' || $type == 'platform')) {
    $found = db_query("SELECT i.iid FROM {hosting_package_instance} i
                       INNER JOIN {hosting_package} p ON p.nid = i.package_id
                       WHERE i.iid = :iid AND i.rid = :platform AND p.package_type = 'profile'",
                       array(':iid' => $ref, ':platform' => $platform))->fetchField();
    if ($found) {
      $other = $type . ' ' . $ref . ' and the profile instance ' . $ref . ' of platform ' . $platform . ' share their number and platform';
    }
  }
  elseif ($platform > 0 && $type == 'profile') {
    if ($ref == $platform) {
      $other = 'the profile instance ' . $ref . ' and platform ' . $platform . ', which holds it, share their number';
    }
    else {
      $site = db_query("SELECT n.nid FROM {node} n INNER JOIN {hosting_site} s ON s.vid = n.vid
                        WHERE n.nid = :nid AND n.type = 'site' AND s.platform = :platform",
                        array(':nid' => $ref, ':platform' => $platform))->fetchField();
      if ($site) {
        $other = 'the profile instance ' . $ref . ' and site ' . $ref . ' share their number and platform ' . $platform;
      }
      // A profile's rows are never switched on: one that is comes from a site
      // of the same number, such as one that left this platform and whose
      // rows here were kept as possibly the profile's.
      elseif (db_query_range("SELECT 1 FROM {hosting_package_instance} WHERE rid = :rid AND platform = :platform AND status = 1", 0, 1, array(':rid' => $ref, ':platform' => $platform))->fetchField()) {
        $other = 'the profile instance ' . $ref . ' of platform ' . $platform . ' holds rows of a site of the same number';
      }
    }
  }
  if ($other !== '') {
    watchdog('hosting_package', 'Package records that cannot be compared: @other.', array('@other' => $other), WATCHDOG_WARNING);
  }
  $ambiguous[$key] = $other;
  return $ambiguous[$key];
}

/**
 * A temporary table of an entity's package rows, for the comparisons.
 *
 * @param int $ref
 *   A site or platform nid, or a profile instance iid.
 * @param string $type
 *   'site', 'platform' or 'profile': only the rows a sync of that kind writes
 *   are read, those of its own platform or of none (rows from before the
 *   platform column). NULL reads every row of the number, as before.
 *
 * @return string
 *   The table's name.
 */
function _hosting_package_temporary_table($ref, $type = NULL) {
  static $names = array();

  $key = ($type === NULL ? '' : $type) . ':' . $ref;
  if (!isset($names[$key])) {
    $scope = NULL;
    if ($type !== NULL) {
      // An unknown platform (a site or instance gone) reads no rows rather
      // than another entity's.
      $scope = array(0, hosting_package_ref_platform($ref, $type));
    }
    // Generate a unique table name for this $ref.
    if ($scope === NULL) {
      $names[$key] = db_query_temporary("SELECT p.nid, p.short_name, p.old_short_name, i.version_code, i.schema_version, i.version, i.status
                FROM {hosting_package} p
                LEFT JOIN {hosting_package_instance} i
                ON p.nid = i.package_id
                WHERE i.rid = :rid and i.platform != :platform",
                array( ':rid' => $ref, ':platform' => HOSTING_PACKAGE_INSTANCE_EXCLUDE));
    }
    else {
      $names[$key] = db_query_temporary("SELECT p.nid, p.short_name, p.old_short_name, i.version_code, i.schema_version, i.version, i.status
                FROM {hosting_package} p
                LEFT JOIN {hosting_package_instance} i
                ON p.nid = i.package_id
                WHERE i.rid = :rid AND i.platform IN (:scope) AND i.platform != :platform",
                array(':rid' => $ref, ':scope' => $scope, ':platform' => HOSTING_PACKAGE_INSTANCE_EXCLUDE));
    }

  }

  return $names[$key];
}

/**
 * Helper to determine if a particular site has a module installed.
 */
function _hosting_package_site_has_module($node, $module) {
  // The site's own rows: a profile instance can carry the site's nid.
  $scope = array(0, HOSTING_PACKAGE_INSTANCE_EXCLUDE);
  if (!empty($node->platform)) {
    $scope[] = (int) $node->platform;
  }
  $package = hosting_package_instance_load(array('rid' => $node->nid, 'p.short_name' => $module, 'i.platform' => $scope));
  if (!is_object($package)) {
    return FALSE;
  }
  return $package->status;
}
